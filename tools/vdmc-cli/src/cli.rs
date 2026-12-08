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
