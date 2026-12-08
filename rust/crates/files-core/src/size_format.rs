// Copyright (c) Files Community
// Licensed under the MIT License.

//! Human-readable byte sizes.
//!
//! Port of the `ToSizeString` family in `src/Files.App/Extensions/StringExtensions.cs`.
//! The C# code builds on `ByteSize.ToString()`/`ToBinaryString()` (decimal vs.
//! binary units) and then replaces the unit abbreviation with a localized
//! resource. The Rust port returns stable, locale-neutral abbreviations; the UI
//! layer can swap them for localized strings later.
//!
//! ```
//! use files_core::size_format::{format_size, SizeUnitFormat};
//! assert_eq!(format_size(1_500, SizeUnitFormat::Binary), "1.46 KB");
//! assert_eq!(format_size(1_500, SizeUnitFormat::Decimal), "1.5 KB");
//! ```

/// Selects decimal (`KB` = 1000 bytes) or binary (`KiB` = 1024 bytes) units.
///
/// Mirrors `SizeUnitTypes` in `src/Files.App/Data/Enums/SizeUnitTypes.cs`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum SizeUnitFormat {
    /// `ByteSize.ToString()`: powers of 1000.
    Decimal,
    /// `ByteSize.ToBinaryString()`: powers of 1024, the Files default.
    #[default]
    Binary,
}

const DECIMAL_UNITS: [&str; 7] = ["B", "KB", "MB", "GB", "TB", "PB", "EB"];
const BINARY_UNITS: [&str; 7] = ["B", "KB", "MB", "GB", "TB", "PB", "EB"];

/// Formats a byte count the way the Files UI does.
///
/// Values below one unit show one decimal place; larger values show up to two
/// decimal places with trailing zeros removed.
pub fn format_size(bytes: u128, format: SizeUnitFormat) -> String {
    let (base, units): (u128, &[&str; 7]) = match format {
        SizeUnitFormat::Decimal => (1000, &DECIMAL_UNITS),
        SizeUnitFormat::Binary => (1024, &BINARY_UNITS),
    };

    if bytes < base {
        return format!("{bytes} B");
    }

    let mut exponent = 0usize;
    let mut divisor: u128 = base;
    while bytes / divisor >= base && exponent + 2 < units.len() {
        divisor *= base;
        exponent += 1;
    }

    let value = bytes as f64 / divisor as f64;
    let text = if value >= 10.0 {
        // Whole-ish numbers keep one decimal place so "99.5 MB" stays readable.
        format!("{value:.1}")
    } else {
        format!("{value:.2}")
    };

    let text = trim_trailing_zeros(&text);
    format!("{text} {}", units[exponent + 1])
}

/// Same as [`format_size`] with the Files default (binary) units.
pub fn format_size_binary(bytes: u128) -> String {
    format_size(bytes, SizeUnitFormat::Binary)
}

fn trim_trailing_zeros(text: &str) -> String {
    if let Some(pos) = text.find('.') {
        let trimmed = text.trim_end_matches('0').trim_end_matches('.');
        if trimmed.is_empty() {
            text[..pos].to_string()
        } else {
            trimmed.to_string()
        }
    } else {
        text.to_string()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn bytes_below_one_unit_are_unscaled() {
        assert_eq!(format_size(0, SizeUnitFormat::Decimal), "0 B");
        assert_eq!(format_size(999, SizeUnitFormat::Binary), "999 B");
        assert_eq!(format_size(1, SizeUnitFormat::Decimal), "1 B");
    }

    #[test]
    fn binary_units_walk_by_1024() {
        assert_eq!(format_size(1024, SizeUnitFormat::Binary), "1 KB");
        assert_eq!(format_size(1536, SizeUnitFormat::Binary), "1.5 KB");
        assert_eq!(format_size(1024 * 1024, SizeUnitFormat::Binary), "1 MB");
        assert_eq!(format_size(1024u128.pow(3), SizeUnitFormat::Binary), "1 GB");
        assert_eq!(
            format_size(
                5 * 1024u128.pow(4) + 512 * 1024u128.pow(3),
                SizeUnitFormat::Binary
            ),
            "5.5 TB"
        );
    }

    #[test]
    fn decimal_units_walk_by_1000() {
        assert_eq!(format_size(1500, SizeUnitFormat::Decimal), "1.5 KB");
        assert_eq!(format_size(999, SizeUnitFormat::Decimal), "999 B");
        assert_eq!(format_size(2_500_000, SizeUnitFormat::Decimal), "2.5 MB");
    }

    #[test]
    fn large_values_use_smaller_precision() {
        assert_eq!(
            format_size(150 * 1024 * 1024, SizeUnitFormat::Binary),
            "150 MB"
        );
        assert_eq!(format_size(10 * 1024, SizeUnitFormat::Binary), "10 KB");
    }
}
