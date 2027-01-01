# Build scripts

Build scripts must be deterministic, fail on errors, and keep generated output under `build/`. CI should use the same entry points as local development. Downloaded source archives and extracted trees belong under `.sources/` and are not committed.
