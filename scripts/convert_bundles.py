#!/usr/bin/env python3
"""Parallel PC -> iOS AssetBundle + Metal Shader + ASTC Texture converter."""
import argparse, os, shutil, subprocess, sys, time
from concurrent.futures import ThreadPoolExecutor, as_completed

def main():
    ap = argparse.ArgumentParser(description="Convert RoR2 PC AssetBundles to iOS Metal/ASTC LZ4 bundles.")
    ap.add_argument("--src", required=True, help="Path to Risk of Rain 2_Data/StreamingAssets/aa/StandaloneWindows64")
    ap.add_argument("--out", required=True, help="Output directory for converted iOS LZ4 bundles")
    ap.add_argument("--tmp", required=True, help="Scratch temp directory")
    ap.add_argument("--tools-bin", required=True, help="Directory containing built BundleConv, ShaderGraft, BundlePack")
    ap.add_argument("--hlslcc", required=True, help="Path to hlslcc_cli binary")
    ap.add_argument("--native-dir", required=True, help="Directory containing libTexture2DDecoderNative.dylib and libastcenc.dylib")
    ap.add_argument("--dotnet", default=shutil.which("dotnet") or "dotnet", help="Path to dotnet CLI")
    ap.add_argument("--workers", type=int, default=min(8, os.cpu_count() or 4), help="Parallel worker threads")
    args = ap.parse_args()

    os.makedirs(args.out, exist_ok=True)
    os.makedirs(args.tmp, exist_ok=True)

    bundle_conv = os.path.join(args.tools_bin, "BundleConv", "BundleConv.dll")
    shader_graft = os.path.join(args.tools_bin, "ShaderGraft", "ShaderGraft.dll")
    bundle_pack = os.path.join(args.tools_bin, "BundlePack", "BundlePack.dll")

    env = os.environ.copy()
    env["DOTNET_ROLL_FORWARD"] = "Major"
    env["R2_NATIVE_DIR"] = os.path.abspath(args.native_dir)
    env["R2_TEXDEC"] = os.path.join(os.path.abspath(args.native_dir), "libTexture2DDecoderNative.dylib")
    env["R2_ASTCENC"] = os.path.join(os.path.abspath(args.native_dir), "libastcenc.dylib")

    bundles = sorted(f for f in os.listdir(args.src) if f.endswith(".bundle"))
    todo = [f for f in bundles if not os.path.isfile(os.path.join(args.out, f))]
    print(f"[convert_bundles] Total bundles: {len(bundles)}, remaining: {len(todo)}", flush=True)
    if not todo:
        return

    def process_one(name):
        src = os.path.join(args.src, name)
        dst = os.path.join(args.out, name)
        work = os.path.join(args.tmp, name + ".work")
        if os.path.exists(work):
            shutil.rmtree(work)
        os.makedirs(work, exist_ok=True)
        try:
            b1 = os.path.join(work, "1_conv.bundle")
            b2 = os.path.join(work, "2_metal.bundle")
            sg_tmp = os.path.join(work, "sg")
            os.makedirs(sg_tmp, exist_ok=True)
            out_tmp = os.path.join(work, "3_lz4.bundle")

            r1 = subprocess.run([args.dotnet, bundle_conv, src, b1], env=env, capture_output=True, text=True)
            if r1.returncode != 0:
                return (name, False, f"BundleConv failed ({r1.returncode}): {r1.stdout}\n{r1.stderr}")

            r2 = subprocess.run([args.dotnet, shader_graft, b1, b2, args.hlslcc, sg_tmp], env=env, capture_output=True, text=True)
            if r2.returncode != 0:
                return (name, False, f"ShaderGraft failed ({r2.returncode}): {r2.stdout}\n{r2.stderr}")

            r3 = subprocess.run([args.dotnet, bundle_pack, b2, out_tmp], env=env, capture_output=True, text=True)
            if r3.returncode != 0:
                return (name, False, f"BundlePack failed ({r3.returncode}): {r3.stdout}\n{r3.stderr}")

            shutil.move(out_tmp, dst)
            return (name, True, "")
        finally:
            shutil.rmtree(work, ignore_errors=True)

    t0 = time.time()
    done = 0
    failed = []
    print(f"[convert_bundles] Starting {args.workers} workers...", flush=True)
    with ThreadPoolExecutor(max_workers=args.workers) as ex:
        futs = {ex.submit(process_one, n): n for n in todo}
        for fut in as_completed(futs):
            name, ok, err = fut.result()
            done += 1
            if not ok:
                failed.append((name, err))
                print(f"FAIL [{done}/{len(todo)}] {name}: {err[:400]}", flush=True)
            elif done % 100 == 0 or done == len(todo):
                print(f"Progress: {done}/{len(todo)} ({time.time() - t0:.1f}s, {len(failed)} failed)", flush=True)

    print(f"[convert_bundles] DONE: {done - len(failed)}/{len(todo)} succeeded, {len(failed)} failed in {time.time() - t0:.1f}s", flush=True)
    if failed:
        log_p = os.path.join(args.out, "bundle_failures.log")
        with open(log_p, "w") as f:
            for n, e in failed:
                f.write(f"=== {n} ===\n{e}\n")
        sys.exit(1)

if __name__ == "__main__":
    main()
