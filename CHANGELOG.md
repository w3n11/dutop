# Changelog

## [1.2.0] - 2026-12-08
### Added
* `-t size` threshold filter with unit support (`4K`, `10M`, `2G`, ...)
* `-T` flag to count directories, files, and symlinks
* `Makefile` and automated test suite (`test.sh`)

### Changed
* Replaced `compile.sh` with `Makefile`

### Fixed
* Fixed `getopt` argument parsing and `const`-correctness in `cmp_entries`
* Functions made `static`

## [1.1.0] - 2026-10-25

### Added
* Automatic color output when printing to a terminal (disabled when piped or redirected)
* `-c` force color output (into the file for example)
* `-C` monochrome
* `-i` ignore hidden files

## [1.0.0] - 2026-10-24
### Added
- Initial release