use encoding::all::ISO_8859_1;
use encoding::{DecoderTrap, Encoding};
use std::io::{self, Write};
use std::{env, fs, process};

fn main() -> io::Result<()> {
    let path = env::args_os().nth(1).ok_or_else(|| {
        io::Error::new(io::ErrorKind::InvalidInput, "expected a Lua script path")
    })?;
    let script = match String::from_utf8(fs::read(path)?) {
        Ok(script) => script,
        // Some Lua conformance fixtures contain literal Latin-1 bytes.
        Err(err) => ISO_8859_1
            .decode(err.as_bytes(), DecoderTrap::Strict)
            .map_err(|source| io::Error::new(io::ErrorKind::InvalidData, source.into_owned()))?,
    };
    match zenroom::zenroom_exec(&script, "", "", "") {
        Ok(result) => io::stdout().write_all(result.output.as_bytes())?,
        Err(err) => {
            let code = match &err {
                zenroom::ZenError::Execution { status, .. } => status.code().unwrap_or(1),
                _ => 1,
            };
            let _ = writeln!(io::stderr(), "{err}");
            process::exit(code);
        }
    }
    Ok(())
}
