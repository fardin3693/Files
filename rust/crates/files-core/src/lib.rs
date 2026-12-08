// Copyright (c) Files Community
// Licensed under the MIT License.

//! Platform-neutral building blocks for the Rust port of Files.
//!
//! The modules mirror the C# services they are ported from so behaviour can be
//! diffed side by side during the migration:
//!
//! | Module            | C# source                                                    |
//! | ----------------- | ------------------------------------------------------------ |
//! | `natural_sort`    | `src/Files.App/Helpers/NaturalStringComparer.cs`             |
//! | `size_format`     | `src/Files.Shared/Extensions/NumberExtensions.cs` (ToSizeString) |
//! | `file_extensions` | `src/Files.Shared/Helpers/FileExtensionHelpers.cs`           |

pub mod file_extensions;
pub mod natural_sort;
pub mod size_format;
