use base64::{engine::general_purpose, Engine as _};
use std::ffi::OsString;
use std::fmt;
use std::io::{self, Read, Write};
use std::process::{Command, ExitStatus, Stdio};
use std::sync::Arc;
use std::thread::{self, ScopedJoinHandle};

#[derive(Clone, Debug)]
pub struct ZenResult {
    pub output: String,
    pub logs: String,
}

#[derive(Clone, Debug)]
pub enum ZenError {
    Execution {
        status: ExitStatus,
        logs: String,
    },
    InvalidInput(std::ffi::NulError),
    Launch {
        program: OsString,
        source: Arc<io::Error>,
    },
    Transport {
        operation: &'static str,
        source: Arc<io::Error>,
    },
}

impl From<std::ffi::NulError> for ZenError {
    fn from(err: std::ffi::NulError) -> Self {
        Self::InvalidInput(err)
    }
}

impl fmt::Display for ZenError {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        match self {
            Self::Execution { status, logs } => write!(f, "Execution failed ({status}):\n{logs}"),
            Self::InvalidInput(err) => write!(f, "Invalid input: {err}"),
            Self::Launch { program, source } => {
                write!(f, "Could not start {}: {source}", program.to_string_lossy())
            }
            Self::Transport { operation, source } => {
                write!(f, "Could not {operation}: {source}")
            }
        }
    }
}

impl std::error::Error for ZenError {
    fn source(&self) -> Option<&(dyn std::error::Error + 'static)> {
        match self {
            Self::Execution { .. } => None,
            Self::InvalidInput(error) => Some(error),
            Self::Launch { source, .. } | Self::Transport { source, .. } => Some(source.as_ref()),
        }
    }
}

fn transport_error(operation: &'static str, source: io::Error) -> ZenError {
    ZenError::Transport {
        operation,
        source: Arc::new(source),
    }
}

fn read_pipe(mut pipe: impl Read) -> io::Result<Vec<u8>> {
    let mut bytes = Vec::new();
    pipe.read_to_end(&mut bytes)?;
    Ok(bytes)
}

fn finish_pipe<T>(
    worker: ScopedJoinHandle<'_, io::Result<T>>,
    operation: &'static str,
) -> Result<T, ZenError> {
    worker
        .join()
        .map_err(|_| {
            transport_error(
                operation,
                io::Error::new(io::ErrorKind::Other, "pipe worker stopped unexpectedly"),
            )
        })?
        .map_err(|error| transport_error(operation, error))
}

fn execute(command: &mut Command, conf: &str, fields: [&str; 5]) -> Result<ZenResult, ZenError> {
    let mut zen_input = String::from(conf);
    zen_input.push('\n');
    for field in fields {
        general_purpose::STANDARD.encode_string(field, &mut zen_input);
        zen_input.push('\n');
    }

    let mut child = command
        .stdin(Stdio::piped())
        .stderr(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()
        .map_err(|source| ZenError::Launch {
            program: command.get_program().to_owned(),
            source: Arc::new(source),
        })?;

    thread::scope(|scope| {
        let mut reaped = false;
        let result = (|| {
            let (mut stdin, stdout, stderr) =
                match (child.stdin.take(), child.stdout.take(), child.stderr.take()) {
                    (Some(stdin), Some(stdout), Some(stderr)) => (stdin, stdout, stderr),
                    _ => {
                        return Err(transport_error(
                            "open executor pipes",
                            io::Error::new(io::ErrorKind::BrokenPipe, "missing child pipe"),
                        ))
                    }
                };
            // Drain both outputs while writing so a full pipe cannot stall the child.
            let writer = thread::Builder::new()
                .spawn_scoped(scope, move || stdin.write_all(zen_input.as_bytes()))
                .map_err(|error| transport_error("start executor stdin writer", error))?;
            let output = thread::Builder::new()
                .spawn_scoped(scope, move || read_pipe(stdout))
                .map_err(|error| transport_error("start executor stdout reader", error))?;
            let logs = thread::Builder::new()
                .spawn_scoped(scope, move || read_pipe(stderr))
                .map_err(|error| transport_error("start executor stderr reader", error))?;

            let status = child
                .wait()
                .map_err(|error| transport_error("wait for executor", error))?;
            reaped = true;
            let written = finish_pipe(writer, "write executor stdin");
            let output = finish_pipe(output, "read executor stdout");
            let logs = finish_pipe(logs, "read executor stderr");
            if !status.success() {
                return Err(ZenError::Execution {
                    status,
                    logs: logs
                        .map(|bytes| String::from_utf8_lossy(&bytes).into_owned())
                        .unwrap_or_default(),
                });
            }
            written?;
            Ok(ZenResult {
                output: String::from_utf8_lossy(&output?).into_owned(),
                logs: String::from_utf8_lossy(&logs?).into_owned(),
            })
        })();
        if !reaped {
            // End the child before the scope joins any workers still waiting on its pipes.
            let _ = child.kill();
            let _ = child.wait();
        }
        result
    })
}

pub fn zencode_exec_extra(
    script: &str,
    conf: &str,
    keys: &str,
    data: &str,
    extra: &str,
    context: &str,
) -> Result<ZenResult, ZenError> {
    execute(
        &mut Command::new("zencode-exec"),
        conf,
        [script, keys, data, extra, context],
    )
}

pub fn zencode_exec(
    script: &str,
    conf: &str,
    keys: &str,
    data: &str,
) -> Result<ZenResult, ZenError> {
    zencode_exec_extra(script, conf, keys, data, "", "")
}

/// Run a Lua script through lua-exec and report VM failures with their diagnostics.
pub fn zenroom_exec(
    script: &str,
    conf: &str,
    keys: &str,
    data: &str,
) -> Result<ZenResult, ZenError> {
    execute(
        &mut Command::new("lua-exec"),
        conf,
        [script, keys, data, "", ""],
    )
}

#[cfg(test)]
mod tests {
    use crate::*;
    use serde_json::Value;

    #[test]
    fn missing_executor_reports_launch_error() {
        let missing = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("missing-executor");
        match execute(&mut Command::new(&missing), "", ["", "", "", "", ""]) {
            Err(ZenError::Launch { program, source }) => {
                assert_eq!(program, missing.as_os_str());
                assert_eq!(source.kind(), io::ErrorKind::NotFound);
            }
            other => panic!("expected launch failure, got {:?}", other),
        }
    }

    #[cfg(unix)]
    #[test]
    fn failed_write_to_successful_child_reports_transport_error() {
        let mut command = Command::new("/bin/sh");
        command.args(["-c", "exec 0<&-; printf 'discarded'; exit 0"]);
        // A request larger than the pipe buffer cannot complete after the child closes stdin.
        let script = "x".repeat(2 * 1024 * 1024);
        match execute(&mut command, "", [&script, "", "", "", ""]) {
            Err(ZenError::Transport { operation, source }) => {
                assert_eq!(operation, "write executor stdin");
                assert_eq!(source.kind(), io::ErrorKind::BrokenPipe);
            }
            other => panic!("expected a broken stdin pipe, got {:?}", other),
        }
    }

    #[cfg(unix)]
    #[test]
    fn nonzero_child_status_survives_failed_request_write() {
        let mut command = Command::new("/bin/sh");
        command.args(["-c", "exec 0<&-; printf 'safe diagnostic' >&2; exit 7"]);
        let script = "x".repeat(2 * 1024 * 1024);
        match execute(&mut command, "", [&script, "", "", "", ""]) {
            Err(ZenError::Execution { status, logs }) => {
                assert_eq!(status.code(), Some(7));
                assert_eq!(logs, "safe diagnostic");
            }
            other => panic!("expected the child failure, got {:?}", other),
        }
    }

    #[test]
    fn lua_exec_preserves_output_and_reports_errors() {
        let script = format!("-- {}\nprint('first')\nprint('second')", "x".repeat(16_384));
        let result = zenroom_exec(&script, "", "", "").unwrap();
        assert_eq!(result.output, "first\nsecond\n");

        match zenroom_exec("error('intentional failure')", "", "", "") {
            Err(ZenError::Execution { status, logs }) => {
                assert_eq!(status.code(), Some(1));
                assert!(logs.contains("Lua script error"));
                assert!(!logs.contains("intentional failure"));
            }
            other => panic!("expected Lua execution failure, got {:?}", other),
        }
    }

    const SAMPLE_SCRIPT: &str = r#"
    Scenario 'ecdh': Create the keypair
    Scenario 'schnorr'
    Given that I am known as 'Alice'
    When I create the ecdh key
    and I create the schnorr key
    Then print my 'keyring'
    "#;

    const EXTRA_USAGE: &str = r#"Scenario 'ecdh': Create the keypair
Given I have a 'string' named 'keys'
Given I have a 'string' named 'data'
Given I have a 'string' named 'extra'
Then print data
"#;
    #[test]
    fn simple_script() -> Result<(), ZenError> {
        let result = zencode_exec(SAMPLE_SCRIPT, "", "", "")?;

        let json: Value = serde_json::from_str(&result.output).unwrap();
        let keypair = json
            .as_object()
            .unwrap()
            .get("Alice")
            .unwrap()
            .get("keyring")
            .unwrap();
        assert!(keypair.get("ecdh").is_some());
        assert!(keypair.get("schnorr").is_some());

        Ok(())
    }

    #[test]
    fn extra_usage() -> Result<(), ZenError> {
        let result = zencode_exec_extra(
            EXTRA_USAGE,
            "",
            "{\"keys\": \"keys\"}",
            "{\"data\": \"data\"}",
            "{\"extra\": \"extra\"}",
            "",
        )?;

        let json: Value = serde_json::from_str(&result.output).unwrap();
        assert!(json.get("data").unwrap() == "data");
        assert!(json.get("extra").unwrap() == "extra");
        assert!(json.get("keys").unwrap() == "keys");

        Ok(())
    }

    #[test]
    fn threaded_exec() -> Result<(), ZenError> {
        const NUM_THREADS: usize = 5;
        let mut threads = Vec::new();
        for _ in 0..NUM_THREADS {
            threads.push(std::thread::spawn(|| {
                zencode_exec(SAMPLE_SCRIPT, "", "", "")
            }));
        }
        for thread in threads {
            thread.join().expect("thread should not panic")?;
        }
        Ok(())
    }
}
