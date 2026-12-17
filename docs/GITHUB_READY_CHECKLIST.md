# GitHub Push Checklist

## Pre-Push Audit Summary

1. **Frozen `v1.0` Integrity**: All 68 frozen files tracked by `DESIGN_LOCK_SHA256.json` remain untouched (`verify_design_lock.bat` passes 68/68).
2. **Added GitHub-Required Files**:
   - `.gitignore` (excludes `bin/*.exe`, `build/`, `*.o`, `__pycache__/`, etc.)
   - `LICENSE` (MIT License)
   - `.github/workflows/ci.yml` (runs `verify_design_lock.bat`, `audit_waveforms.py`, `test_novelty.py`, `qca_noc_sim.py --verify`, and builds `noc_qca_novelty_tb` with SystemC)
   - Cross-platform `CMakeLists.txt` (builds portable `noc_qca_novelty_tb` on Linux/macOS/Windows, and legacy Win32 testbenches on Windows)
3. **Novelty Package (`novelty/`)**:
   - `novelty/include/qos_arbiter.h`
   - `novelty/include/congestion_monitor.h`
   - `novelty/include/qca_router.h`
   - `novelty/src/noc_qca_novelty_tb.cpp`
   - `novelty/sim/qca_noc_sim.py`
   - `novelty/tests/test_novelty.py`
   - `novelty/results/*` (CSVs and PNG charts)
   - `novelty/README.md`

## Machine-Specific Note Before Running Legacy Windows Batch Scripts on Another PC

- `build.ps1` and `.vscode/c_cpp_properties.json` in the frozen `v1.0` snapshot still contain `C:\Users\thali\OneDrive\Desktop\systemc-3.0.2\install` and `C:\msys64\ucrt64\bin\g++.exe` (kept untouched so `verify_design_lock.bat` passes).
- On a new Windows machine, either set `$env:SYSTEMC_ROOT` before running `build.bat` / `run_all.bat`, or use `CMakeLists.txt` with `-DSYSTEMC_ROOT=...`.

## Commands to Push to GitHub

```powershell
git config user.name "sai-2206"
git config user.email "kvnpsaidineshmuvvala@gmail.com"
git add .
git status
git commit -m "3x3 Mesh Network-on-Chip using SystemC with QoS-aware and 2-hop congestion-aware adaptive routing"
git remote add origin https://github.com/sai-2206/3x3-Mesh-NetworkOnChip-SystemC.git
git push -u origin main
```
