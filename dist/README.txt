led-vdis-renderer.exe is the verified x64 Release build made on 2026-08-20.

This binary was built without a local Vicon DataStream SDK, so it supports
--simulate but intentionally rejects live Vicon mode with a clear error.
Rebuild from the parent source directory with VICON_DATASTREAM_SDK_DIR to create
the production Vicon-enabled executable. See the parent README.md.
