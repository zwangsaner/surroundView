# tomlplusplus Vendor Slot

Put a vendored `tomlplusplus` checkout here when the target build environment
does not provide a CMake package named `tomlplusplus::tomlplusplus`.

Expected header path:

```text
third_party/tomlplusplus/include/toml++/toml.hpp
```

This repository intentionally does not fetch dependencies during CMake
configure, so vehicle builds stay deterministic and do not require network
access.
