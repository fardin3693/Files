// Copyright (c) Files Community
// Licensed under the MIT License.

//! Natural ("human") ordering of file names.
//!
//! Port of `NaturalStringComparer` in `src/Files.App/Helpers/NaturalStringComparer.cs`.
//! The C# comparer is culture-aware; the Rust port is ordinal by design so the
//! behaviour is identical on every OS. Case-insensitive (ASCII) comparision is
//! used when `ignore_case` is requested, matching the app default of
//! `StringComparison.CurrentCultureIgnoreCase` for ASCII names.
//!
//! Rules carried over from the C# implementation:
//! - A trailing extension is compared only after the stems are equal
//!   (`file2.txt` sorts before `file10.txt`, `a.txt` after `a.bin`).
//! - Digit runs compare numerically with leading zeros significant only as a
//!   tie-breaker (`"033"` sorts before `"33"`).
//! - `-` and `_` between two alphanumeric characters are ignored.
//!
//! Use [`natural_cmp`] inside [`sort_by`](slice::sort_by):
//!
//! ```
//! use files_core::natural_sort::natural_cmp;
//! let mut names = ["file10.txt", "file2.txt", "file1.txt"];
//! names.sort_by(|a, b| natural_cmp(a, b, false));
//! assert_eq!(names, ["file1.txt", "file2.txt", "file10.txt"]);
//! ```

use std::cmp::Ordering;

/// Compares `x` and `y` the way Files orders items in a listing.
pub fn natural_cmp(x: &str, y: &str, ignore_case: bool) -> Ordering {
    if x == y {
        return Ordering::Equal;
    }

    match (extension_position(x), extension_position(y)) {
        (Some(x_ext), Some(y_ext)) => {
            let names = compare_run(&x.as_bytes()[..x_ext], &y.as_bytes()[..y_ext], ignore_case);
            if names != Ordering::Equal {
                names
            } else {
                compare_run(&x.as_bytes()[x_ext..], &y.as_bytes()[y_ext..], ignore_case)
            }
        }
        _ => compare_run(x.as_bytes(), y.as_bytes(), ignore_case),
    }
}

/// Natural ordering with case-sensitive comparison, as used by the CLI.
pub fn natural_cmp_ordinal(x: &str, y: &str) -> Ordering {
    natural_cmp(x, y, false)
}

/// Natural ordering with case-insensitive comparison.
pub fn natural_cmp_ignore_case(x: &str, y: &str) -> Ordering {
    natural_cmp(x, y, true)
}

/// Sorts a slice of strings in place using [`natural_cmp`].
pub fn sort_natural(items: &mut [String], ignore_case: bool) {
    items.sort_by(|a, b| natural_cmp(a, b, ignore_case));
}

fn extension_position(name: &str) -> Option<usize> {
    // Same rule as the C# helper: the last '.' that is not the first character.
    name.as_bytes()
        .iter()
        .rposition(|&b| b == b'.')
        .filter(|&pos| pos > 0)
}

fn is_ignorable_separator(bytes: &[u8], index: usize) -> bool {
    match bytes[index] {
        b'-' | b'_' => {
            if index == 0 {
                bytes.len() > 1 && bytes[1].is_ascii_alphanumeric()
            } else if index + 1 == bytes.len() {
                bytes.len() > 1 && bytes[bytes.len() - 2].is_ascii_alphanumeric()
            } else {
                bytes[index - 1].is_ascii_alphanumeric() && bytes[index + 1].is_ascii_alphanumeric()
            }
        }
        _ => false,
    }
}

fn compare_run(mut x: &[u8], mut y: &[u8], ignore_case: bool) -> Ordering {
    loop {
        let mut i = 0;
        let length = x.len().min(y.len());

        while i < length {
            while i < x.len()
                && i < y.len()
                && is_ignorable_separator(x, i)
                && is_ignorable_separator(y, i)
            {
                i += 1;
            }

            if i >= x.len() || i >= y.len() {
                break;
            }

            if x[i].is_ascii_digit() && y[i].is_ascii_digit() {
                let (x_num, x_rest) = split_number(&x[i..]);
                let (y_num, y_rest) = split_number(&y[i..]);

                let compare = compare_numbers(x_num, y_num);
                if compare != Ordering::Equal {
                    return compare;
                }

                x = x_rest;
                y = y_rest;
                i = 0;
                break;
            }

            if x[i] == y[i] {
                i += 1;
                continue;
            }

            let left = if ignore_case {
                x[i].to_ascii_lowercase()
            } else {
                x[i]
            };
            let right = if ignore_case {
                y[i].to_ascii_lowercase()
            } else {
                y[i]
            };
            if left != right {
                return left.cmp(&right);
            }

            i += 1;
        }

        if i >= x.len() || i >= y.len() {
            return x.len().cmp(&y.len());
        }

        // A number consumed the rest of both slices; nothing left worth comparing.
        if x.is_empty() && y.is_empty() {
            return Ordering::Equal;
        }
    }
}

fn split_number(bytes: &[u8]) -> (&[u8], &[u8]) {
    let digits = bytes.iter().take_while(|b| b.is_ascii_digit()).count();
    bytes.split_at(digits)
}

fn compare_numbers(x: &[u8], y: &[u8]) -> Ordering {
    let x_trimmed = trim_leading_zeros(x);
    let y_trimmed = trim_leading_zeros(y);

    // Longer digit runs are larger because leading zeros were removed.
    let magnitude = x_trimmed.len().cmp(&y_trimmed.len());
    if magnitude != Ordering::Equal {
        return magnitude;
    }

    let compare = x_trimmed.cmp(y_trimmed);
    if compare != Ordering::Equal {
        return compare;
    }

    // Equal value: fewer leading zeros first ("033" < "33").
    y.len().cmp(&x.len())
}

fn trim_leading_zeros(bytes: &[u8]) -> &[u8] {
    let start = bytes.iter().take_while(|&&b| b == b'0').count();
    &bytes[start..]
}

#[cfg(test)]
mod tests {
    use super::*;

    fn sorted(names: &[&str]) -> Vec<String> {
        let mut items: Vec<String> = names.iter().map(|s| (*s).to_string()).collect();
        sort_natural(&mut items, true);
        items
    }

    #[test]
    fn orders_numbers_numerically() {
        assert_eq!(
            sorted(&["file10.txt", "file2.txt", "file1.txt"]),
            ["file1.txt", "file2.txt", "file10.txt"]
        );
    }

    #[test]
    fn compares_extension_after_stem() {
        assert_eq!(
            sorted(&["a.txt", "a.bin", "a.xyz"]),
            ["a.bin", "a.txt", "a.xyz"]
        );
        // "a" has no extension and sorts by plain comparison against "a.bin".
        assert!(natural_cmp("a", "a.bin", true) == Ordering::Less);
    }

    #[test]
    fn leading_zeros_break_ties() {
        assert_eq!(natural_cmp("033", "33", false), Ordering::Less);
        assert_eq!(natural_cmp("33", "33", false), Ordering::Equal);
        assert_eq!(natural_cmp("34", "33", false), Ordering::Greater);
    }

    #[test]
    fn separators_are_ignored_only_when_both_sides_have_one() {
        // Same position, both separators: ignored.
        assert_eq!(natural_cmp("my-file2", "my_file2", true), Ordering::Equal);
        // Only one side has a separator: compared as a regular character.
        assert_eq!(natural_cmp("my-file2", "myfile2", true), Ordering::Less);
        assert_eq!(natural_cmp("myfile2", "my-file2", true), Ordering::Greater);
        // A separator next to another separator is not "between" alphanumerics.
        assert_eq!(natural_cmp("my-_file", "my_file", true), Ordering::Less);
    }

    #[test]
    fn ignore_case_folds_ascii() {
        assert_eq!(natural_cmp("Readme.md", "readme.md", true), Ordering::Equal);
        assert_eq!(natural_cmp("Readme.md", "readme.md", false), Ordering::Less);
    }

    #[test]
    fn empty_and_identical_inputs() {
        assert_eq!(natural_cmp("", "", true), Ordering::Equal);
        assert_eq!(natural_cmp("", "a", true), Ordering::Less);
        assert_eq!(natural_cmp("a", "", true), Ordering::Greater);
        assert_eq!(
            natural_cmp(".gitignore", ".gitignore", true),
            Ordering::Equal
        );
    }

    #[test]
    fn mixed_real_world_listing() {
        assert_eq!(
            sorted(&[
                "Chapter 10.md",
                "chapter 2.md",
                "chapter 1.md",
                "Chapter 3.md",
            ]),
            [
                "chapter 1.md",
                "chapter 2.md",
                "Chapter 3.md",
                "Chapter 10.md",
            ]
        );
    }

    #[test]
    fn separates_names_by_punctuation_or_digits() {
        // A space (0x20) sorts before '-', unlike the culture-aware C# comparer.
        assert_eq!(
            natural_cmp("Chapter 3.md", "chapter-1.md", true),
            Ordering::Less
        );
        assert_eq!(
            natural_cmp("chapter-1.md", "chapter 1.md", true),
            Ordering::Greater
        );
    }
}
