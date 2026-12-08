mod cli;

use std::env;
use std::process::{self, Command, Stdio};

fn run() -> Result<i32, String> {
    let cli = cli::parse_args(env::args_os().collect()).unwrap_or_else(|error| error.exit());
    let invocation = cli
        .command
        .invocation()
        .unwrap_or_else(|error| error.exit());
    let cwd =
        env::current_dir().map_err(|error| format!("cannot read current directory: {error}"))?;
    let env_dir = env::var_os("VDMC_BIN_DIR").filter(|dir| !dir.is_empty());
    let path = env::var_os("PATH");
    let name = format!("{}{}", invocation.binary, env::consts::EXE_SUFFIX);
    let binary = cli::find_binary(
        &name,
        cli.bin_dir.as_deref(),
        env_dir.as_deref().map(std::path::Path::new),
        &cwd,
        path.as_deref(),
        is_executable,
    )?;

    let status = Command::new(&binary)
        .args(invocation.args)
        .stdin(Stdio::inherit())
        .stdout(Stdio::inherit())
        .stderr(Stdio::inherit())
        .status()
        .map_err(|error| format!("cannot run {}: {error}", binary.display()))?;
    Ok(status.code().unwrap_or(1))
}

/// A regular file that the current platform can run.
fn is_executable(candidate: &std::path::Path) -> bool {
    let Ok(metadata) = candidate.metadata() else {
        return false;
    };
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        metadata.is_file() && metadata.permissions().mode() & 0o111 != 0
    }
    #[cfg(not(unix))]
    {
        metadata.is_file()
    }
}

fn main() {
    match run() {
        Ok(code) => process::exit(code),
        Err(error) => {
            eprintln!("vdmc: {error}");
            process::exit(1);
        }
    }
}
