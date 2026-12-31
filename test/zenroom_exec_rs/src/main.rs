use encoding::all::ISO_8859_1;
use encoding::{DecoderTrap, Encoding};
use std::{env, fs, process};

fn main() -> std::io::Result<()> {
    let path = env::args_os().nth(1).expect("expected a Lua script path");
    let script = String::from_utf8(fs::read(path)?).unwrap_or_else(|err| {
        // Some Lua conformance fixtures contain literal Latin-1 bytes.
        ISO_8859_1
            .decode(err.as_bytes(), DecoderTrap::Strict)
            .unwrap()
    });
    match zenroom::zenroom_exec(&script, "", "", "") {
        Ok(result) => print!("{}", result.output),
        Err(err) => {
            eprintln!("{}", err);
            process::exit(1);
        }
    }
    Ok(())
}
