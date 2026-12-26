# Contributing

Contributions, bug reports, shader fixes, and device benchmarks are very welcome!

## Ground Rules
1. **Never commit copyrighted game assets** (`.dll`, `.bundle`, `.bnk`, `.wem`, `.ipa`, extracted shaders, or decompiled game source).
2. **Never hardcode local machine paths** — use CLI flags or environment variables (`R2_UNITY_APP`, `R2_NATIVE_DIR`, `R2_WWISE_API_C`).
3. **Verify before opening a PR**:
   ```bash
   ./build_ror2_ios.sh --game "/path/to/Risk of Rain 2" --verify-only
   ```
   Ensure all `.NET` tools build with 0 errors and the native ARM64 Wwise runtime compiles cleanly with `xcrun --sdk iphoneos clang`.
