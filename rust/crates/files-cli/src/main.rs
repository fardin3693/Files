// Copyright (c) Files Community
// Licensed under the MIT License.

//! `files-cli` lists a directory using the Rust port of the natural comparer.
//!
//! This is the reference harness for the migration: it exercises `files-core`
//! the same way the listing code in the C# app will once it is ported.

use std::env;
use std::fs;
use std::io::{self, Write};
use std::path::Path;
use std::process::ExitCode;

use files_core::natural_sort::natural_cmp;
use files_core::size_format::format_size;

struct Options {
    path: String,
    ignore_case: bool,
    show_size: bool,
}

fn print_usage(program: &str, out: &mut impl Write) -> io::Result<()> {
    writeln!(out, "Usage: {program} [OPTIONS] [PATH]")?;
    writeln!(out)?;
    writeln!(out, "List PATH (default: .) with natural ordering.")?;
    writeln!(out)?;
    writeln!(out, "Options:")?;
    writeln!(
        out,
        "  -c, --case-sensitive  Compare names case-sensitively"
    )?;
    writeln!(out, "  -s, --size            Show file sizes")?;
    writeln!(out, "  -h, --help            Print this help")?;
    Ok(())
}

fn parse_args(args: impl Iterator<Item = String>) -> Result<Option<Options>, String> {
    let mut options = Options {
        path: ".".to_string(),
        ignore_case: true,
        show_size: false,
    };
    let mut path_set = false;

    for arg in args {
        match arg.as_str() {
            "-h" | "--help" => return Ok(None),
            "-c" | "--case-sensitive" => options.ignore_case = false,
            "-s" | "--size" => options.show_size = true,
            other if other.starts_with('-') => return Err(format!("unknown option '{other}'")),
            other => {
                if path_set {
                    return Err("only one PATH may be given".to_string());
                }
                options.path = other.to_string();
                path_set = true;
            }
        }
    }

    Ok(Some(options))
}

fn run(options: &Options, out: &mut impl Write) -> io::Result<()> {
    let path = Path::new(&options.path);
    let mut entries = Vec::new();

    for entry in fs::read_dir(path)? {
        let entry = entry?;
        let metadata = match entry.metadata() {
            Ok(metadata) => metadata,
            Err(_) => continue,
        };
        entries.push((
            entry.file_name().to_string_lossy().into_owned(),
            metadata.is_dir(),
            metadata.len(),
        ));
    }

    entries.sort_by(|left, right| natural_cmp(&left.0, &right.0, options.ignore_case));

    for (name, is_dir, len) in entries {
        if is_dir {
            writeln!(out, "{name}/")?;
        } else if options.show_size {
            writeln!(
                out,
                "{name}  {}",
                format_size(len as u128, Default::default())
            )?;
        } else {
            writeln!(out, "{name}")?;
        }
    }

    Ok(())
}

fn main() -> ExitCode {
    let mut args = env::args();
    let program = args
        .next()
        .and_then(|arg| {
            Path::new(&arg)
                .file_name()
                .map(|name| name.to_string_lossy().into_owned())
        })
        .unwrap_or_else(|| "files-cli".to_string());

    let options = match parse_args(args) {
        Ok(Some(options)) => options,
        Ok(None) => {
            let _ = print_usage(&program, &mut io::stdout());
            return ExitCode::SUCCESS;
        }
        Err(message) => {
            let _ = writeln!(io::stderr(), "files-cli: {message}");
            let _ = print_usage(&program, &mut io::stderr());
            return ExitCode::from(2);
        }
    };

    match run(&options, &mut io::stdout()) {
        Ok(()) => ExitCode::SUCCESS,
        Err(error) => {
            let _ = writeln!(io::stderr(), "files-cli: {}: {error}", options.path);
            ExitCode::from(1)
        }
    }
}
