use clap::{builder::NonEmptyStringValueParser, error::ErrorKind, Args, Parser, Subcommand};
use std::ffi::{OsStr, OsString};
use std::path::{Path, PathBuf};

#[derive(Parser)]
#[command(
    about = "Run MPEG V-DMC test model tools",
    disable_help_subcommand = true
)]
pub struct Cli {
    /// Directory containing the C++ binaries
    #[arg(long, value_name = "DIR")]
    pub bin_dir: Option<PathBuf>,
    #[command(subcommand)]
    pub command: Subcommands,
}

#[derive(Subcommand)]
pub enum Subcommands {
    /// Select a time range from a mesh sequence
    Trim(EditArgs),
    /// Crop a mesh sequence to a bounding box
    Crop(EditArgs),
    /// Inspect a mesh sequence and selection
    Probe(ProbeArgs),
    /// Forward arguments to encode
    #[command(disable_help_flag = true)]
    Encode(PassthroughArgs),
    /// Forward arguments to decode
    #[command(disable_help_flag = true)]
    Decode(PassthroughArgs),
    /// Forward arguments to metrics
    #[command(disable_help_flag = true)]
    Metrics(PassthroughArgs),
}

#[derive(Args)]
pub struct EditArgs {
    #[command(flatten)]
    selection: Selection,
    /// Output mesh path or printf-style pattern
    #[arg(short, long, value_parser = NonEmptyStringValueParser::new())]
    output: String,
    /// Output texture path or printf-style pattern
    #[arg(long, value_parser = NonEmptyStringValueParser::new())]
    tex_out: Option<String>,
    /// First output frame index
    #[arg(long, value_parser = NonEmptyStringValueParser::new())]
    output_start: Option<String>,
    /// Drop material and texture references
    #[arg(long)]
    drop_materials: bool,
    /// Overwrite existing outputs
    #[arg(short = 'y', long)]
    overwrite: bool,
}

#[derive(Args)]
pub struct ProbeArgs {
    #[command(flatten)]
    selection: Selection,
}

#[derive(Args)]
struct Selection {
    /// Input mesh path or printf-style pattern
    #[arg(short, long, value_parser = NonEmptyStringValueParser::new())]
    input: String,
    /// Input texture path or printf-style pattern
    #[arg(long, value_parser = NonEmptyStringValueParser::new())]
    tex_in: Option<String>,
    /// Start time (also -ss)
    #[arg(long, allow_hyphen_values = true, value_name = "TIME", value_parser = NonEmptyStringValueParser::new())]
    ss: Option<String>,
    /// End time (also -to)
    #[arg(long, allow_hyphen_values = true, value_name = "TIME", value_parser = NonEmptyStringValueParser::new())]
    to: Option<String>,
    /// Duration
    #[arg(short = 't', long, allow_hyphen_values = true, value_name = "TIME", value_parser = NonEmptyStringValueParser::new())]
    duration: Option<String>,
    /// Frame rate
    #[arg(short = 'r', long, value_parser = NonEmptyStringValueParser::new())]
    fps: Option<String>,
    /// First input frame index
    #[arg(long, value_parser = NonEmptyStringValueParser::new())]
    start_frame: Option<String>,
    /// Number of input frames
    #[arg(long, value_parser = NonEmptyStringValueParser::new())]
    frame_count: Option<String>,
    /// Bounding box as xmin,ymin,zmin,xmax,ymax,zmax
    #[arg(long, allow_hyphen_values = true, value_name = "BOX", value_parser = NonEmptyStringValueParser::new())]
    crop_bbox: Option<String>,
    /// Crop every frame on its own, even when all frames share connectivity
    #[arg(long)]
    crop_per_frame: bool,
}

#[derive(Args)]
pub struct PassthroughArgs {
    #[arg(trailing_var_arg = true, allow_hyphen_values = true)]
    args: Vec<OsString>,
}

pub struct Invocation {
    pub binary: &'static str,
    pub args: Vec<OsString>,
}

impl Subcommands {
    pub fn invocation(self) -> Result<Invocation, clap::Error> {
        match self {
            Self::Trim(edit) => {
                let selection = &edit.selection;
                if selection.ss.is_none() && selection.to.is_none() && selection.duration.is_none()
                {
                    return Err(clap::Error::raw(
                        ErrorKind::MissingRequiredArgument,
                        "trim requires at least one of -ss, -to, or -t\n",
                    ));
                }
                Ok(edit.invocation())
            }
            Self::Crop(edit) => {
                if edit.selection.crop_bbox.is_none() {
                    return Err(clap::Error::raw(
                        ErrorKind::MissingRequiredArgument,
                        "crop requires --crop-bbox\n",
                    ));
                }
                Ok(edit.invocation())
            }
            Self::Probe(probe) => {
                let mut args = probe.selection.cpp_args();
                args.push("--probe=1".into());
                Ok(Invocation {
                    binary: "vdmcTrimCrop",
                    args,
                })
            }
            Self::Encode(passthrough) => Ok(Invocation {
                binary: "encode",
                args: passthrough.args,
            }),
            Self::Decode(passthrough) => Ok(Invocation {
                binary: "decode",
                args: passthrough.args,
            }),
            Self::Metrics(passthrough) => Ok(Invocation {
                binary: "metrics",
                args: passthrough.args,
            }),
        }
    }
}

impl EditArgs {
    fn invocation(self) -> Invocation {
        let mut args = self.selection.cpp_args();
        args.push(format!("--dstMesh={}", self.output).into());
        append_options(
            &mut args,
            [
                ("dstTex", self.tex_out),
                ("dstStartFrameIndex", self.output_start),
                ("dropMaterials", self.drop_materials.then(|| "1".into())),
                ("overwrite", self.overwrite.then(|| "1".into())),
            ],
        );
        Invocation {
            binary: "vdmcTrimCrop",
            args,
        }
    }
}

impl Selection {
    fn cpp_args(self) -> Vec<OsString> {
        let mut args = vec![format!("--srcMesh={}", self.input).into()];
        append_options(
            &mut args,
            [
                ("srcTex", self.tex_in),
                ("startFrameIndex", self.start_frame),
                ("frameCount", self.frame_count),
                ("framerate", self.fps),
                ("ss", self.ss),
                ("to", self.to),
                ("duration", self.duration),
                ("crop-bbox", self.crop_bbox),
                ("cropPerFrame", self.crop_per_frame.then(|| "1".into())),
            ],
        );
        args
    }
}

fn append_options(
    args: &mut Vec<OsString>,
    options: impl IntoIterator<Item = (&'static str, Option<String>)>,
) {
    for (key, value) in options {
        if let Some(value) = value {
            args.push(format!("--{key}={value}").into());
        }
    }
}

fn subcommand_index(args: &[OsString]) -> usize {
    let mut index = 1;
    while let Some(option) = args.get(index).and_then(|arg| arg.to_str()) {
        if option == "--bin-dir" {
            index += 2;
        } else if option.starts_with("--bin-dir=") {
            index += 1;
        } else {
            break;
        }
    }
    index
}

fn normalize_args(mut args: Vec<OsString>) -> Vec<OsString> {
    let index = subcommand_index(&args);
    if matches!(
        args.get(index).and_then(|arg| arg.to_str()),
        Some("trim" | "crop" | "probe")
    ) {
        for arg in args.iter_mut().skip(index + 1) {
            if arg == "--" {
                break;
            }
            if let Some(value) = arg.to_str() {
                if matches!(value, "-ss" | "-to")
                    || value.starts_with("-ss=")
                    || value.starts_with("-to=")
                {
                    *arg = format!("-{value}").into();
                }
            }
        }
    }
    args
}

pub fn parse_args(args: Vec<OsString>) -> Result<Cli, clap::Error> {
    let first_arg = subcommand_index(&args) + 1;
    let leading_separator = args.get(first_arg).is_some_and(|arg| arg == "--");
    let mut cli = Cli::try_parse_from(normalize_args(args))?;
    if leading_separator {
        if let Subcommands::Encode(passthrough)
        | Subcommands::Decode(passthrough)
        | Subcommands::Metrics(passthrough) = &mut cli.command
        {
            // Clap consumes a leading separator before collecting trailing arguments.
            passthrough.args.insert(0, "--".into());
        }
    }
    Ok(cli)
}

pub fn find_binary(
    name: &str,
    bin_dir: Option<&Path>,
    env_dir: Option<&Path>,
    cwd: &Path,
    path: Option<&OsStr>,
    exists: impl Fn(&Path) -> bool,
) -> Result<PathBuf, String> {
    if let Some(dir) = bin_dir.or(env_dir) {
        let candidate = cwd.join(dir).join(name);
        return if exists(&candidate) {
            Ok(candidate)
        } else {
            Err(format!("binary not found: {}", candidate.display()))
        };
    }

    let candidate = cwd.join("build/Release/bin").join(name);
    if exists(&candidate) {
        return Ok(candidate);
    }
    if let Some(found) = path
        .into_iter()
        .flat_map(std::env::split_paths)
        .map(|dir| cwd.join(dir).join(name))
        .find(|candidate| exists(candidate))
    {
        return Ok(found);
    }
    Err(format!(
        "cannot find {name} in ./build/Release/bin or PATH; set --bin-dir or VDMC_BIN_DIR"
    ))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rejects_empty_values() {
        for args in [
            &["vdmc", "crop", "-i", "a", "-o", "b", "--crop-bbox="][..],
            &["vdmc", "trim", "-i", "a", "-o", "b", "-ss", ""][..],
            &["vdmc", "trim", "-i", "", "-o", "b", "-ss", "1"][..],
            &["vdmc", "--bin-dir", "", "encode"][..],
            &["vdmc", "--bin-dir=", "probe", "-i", "a"][..],
        ] {
            assert!(parse_args(args.iter().map(OsString::from).collect()).is_err());
        }
    }

    fn parse(args: &[&str]) -> Cli {
        parse_args(args.iter().map(OsString::from).collect()).unwrap()
    }

    fn check_invocation(args: &[&str], binary: &str, expected: &[&str]) {
        let invocation = parse(args).command.invocation().unwrap();
        assert_eq!(invocation.binary, binary);
        assert_eq!(invocation.args, expected);
    }

    #[test]
    fn rewrites_only_edit_and_probe_options_before_separator() {
        for bin_dir in [&["--bin-dir", "trim"][..], &["--bin-dir=trim"][..]] {
            for subcommand in ["trim", "crop", "probe"] {
                let prefix = [&["vdmc"][..], bin_dir, &[subcommand]].concat();
                let args = [
                    prefix.as_slice(),
                    &["-ss", "1", "-to=2", "-ss=3", "-to", "--", "-ss", "-to=4"],
                ]
                .concat();
                let expected = [
                    prefix.as_slice(),
                    &[
                        "--ss", "1", "--to=2", "--ss=3", "--to", "--", "-ss", "-to=4",
                    ],
                ]
                .concat();
                assert_eq!(
                    normalize_args(args.iter().map(OsString::from).collect()),
                    expected
                );
            }
        }
        let args = ["vdmc", "--bin-dir", "trim", "encode", "-ss", "-to=2"];
        assert_eq!(
            normalize_args(args.iter().map(OsString::from).collect()),
            args
        );
    }

    #[test]
    fn maps_trim_options_to_cpp_argv() {
        check_invocation(
            &[
                "vdmc",
                "trim",
                "-i",
                "in_%04d.obj",
                "-o",
                "out_%04d.obj",
                "--tex-in",
                "in_%04d.png",
                "--tex-out",
                "out_%04d.png",
                "--start-frame",
                "10",
                "--frame-count",
                "60",
                "-r",
                "30000/1001",
                "-ss=-1",
                "-to",
                "1.25",
                "-t",
                "2",
                "--output-start",
                "0",
                "--drop-materials",
                "-y",
            ],
            "vdmcTrimCrop",
            &[
                "--srcMesh=in_%04d.obj",
                "--srcTex=in_%04d.png",
                "--startFrameIndex=10",
                "--frameCount=60",
                "--framerate=30000/1001",
                "--ss=-1",
                "--to=1.25",
                "--duration=2",
                "--dstMesh=out_%04d.obj",
                "--dstTex=out_%04d.png",
                "--dstStartFrameIndex=0",
                "--dropMaterials=1",
                "--overwrite=1",
            ],
        );
    }

    #[test]
    fn maps_crop_with_negative_bbox_and_time() {
        check_invocation(
            &[
                "vdmc",
                "crop",
                "--input",
                "in.ply",
                "--output",
                "out.ply",
                "--crop-bbox",
                "-1,-2,-3,1,2,3",
                "--duration",
                "-00:00:02.5",
            ],
            "vdmcTrimCrop",
            &[
                "--srcMesh=in.ply",
                "--duration=-00:00:02.5",
                "--crop-bbox=-1,-2,-3,1,2,3",
                "--dstMesh=out.ply",
            ],
        );
    }

    #[test]
    fn maps_probe_without_outputs() {
        check_invocation(
            &[
                "vdmc",
                "probe",
                "-i",
                "in.ply",
                "--tex-in",
                "in.png",
                "-to",
                "-1",
                "--crop-bbox=-1,-2,-3,1,2,3",
            ],
            "vdmcTrimCrop",
            &[
                "--srcMesh=in.ply",
                "--srcTex=in.png",
                "--to=-1",
                "--crop-bbox=-1,-2,-3,1,2,3",
                "--probe=1",
            ],
        );
        assert!(Cli::try_parse_from(["vdmc", "probe", "-i", "in.ply", "-o", "out.ply"]).is_err());
    }

    #[test]
    fn forwards_crop_per_frame() {
        check_invocation(
            &[
                "vdmc",
                "crop",
                "-i",
                "in.ply",
                "-o",
                "out.ply",
                "--crop-bbox=0,0,0,1,1,1",
                "--crop-per-frame",
            ],
            "vdmcTrimCrop",
            &[
                "--srcMesh=in.ply",
                "--crop-bbox=0,0,0,1,1,1",
                "--cropPerFrame=1",
                "--dstMesh=out.ply",
            ],
        );
    }

    #[test]
    fn rejects_missing_subcommand_requirements() {
        let trim = parse(&[
            "vdmc",
            "trim",
            "-i",
            "in.ply",
            "-o",
            "out.ply",
            "--crop-bbox=0,0,0,1,1,1",
        ]);
        assert_eq!(
            trim.command.invocation().err().unwrap().kind(),
            ErrorKind::MissingRequiredArgument
        );

        let crop = parse(&["vdmc", "crop", "-i", "in.ply", "-o", "out.ply", "-ss", "1"]);
        assert_eq!(
            crop.command.invocation().err().unwrap().kind(),
            ErrorKind::MissingRequiredArgument
        );
    }

    #[test]
    fn preserves_passthrough_help_and_hyphen_args() {
        for binary in ["encode", "decode", "metrics"] {
            check_invocation(
                &["vdmc", binary, "--help", "-ss", "-1", "--", "-to=2"],
                binary,
                &["--help", "-ss", "-1", "--", "-to=2"],
            );
            check_invocation(
                &["vdmc", "--bin-dir=tools", binary, "--", "--help"],
                binary,
                &["--", "--help"],
            );
        }
    }

    #[test]
    fn searches_in_priority_order() {
        let cwd = Path::new("/repo");
        let flag = Some(Path::new("flag"));
        let env = Some(Path::new("/env"));
        let path = Some(OsStr::new("/missing:/path"));
        let local = cwd.join("build/Release/bin/encode");
        let exists = |candidate: &Path| candidate != Path::new("/missing/encode");
        assert_eq!(
            find_binary("encode", flag, env, cwd, path, exists).unwrap(),
            cwd.join("flag/encode")
        );
        assert_eq!(
            find_binary("encode", None, env, cwd, path, exists).unwrap(),
            Path::new("/env/encode")
        );
        assert_eq!(
            find_binary("encode", None, None, cwd, path, exists).unwrap(),
            local
        );
        assert_eq!(
            find_binary("encode", None, None, cwd, path, |candidate| candidate
                == Path::new("/path/encode"))
            .unwrap(),
            Path::new("/path/encode")
        );
        let error = find_binary("encode", None, None, cwd, path, |_| false).unwrap_err();
        for option in ["build/Release/bin", "PATH", "--bin-dir", "VDMC_BIN_DIR"] {
            assert!(error.contains(option));
        }
    }

    #[test]
    fn explicit_missing_directory_stops_search() {
        let cwd = Path::new("/repo");
        let missing = Some(Path::new("missing"));
        let path = Some(OsStr::new("/path"));
        for (flag, env) in [(missing, Some(Path::new("/valid"))), (None, missing)] {
            let error = find_binary("encode", flag, env, cwd, path, |candidate| {
                assert_eq!(candidate, cwd.join("missing/encode"));
                false
            })
            .unwrap_err();
            assert!(error.contains("/repo/missing/encode"));
        }
    }
}
