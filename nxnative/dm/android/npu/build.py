#!/usr/bin/env python3
"""Build the opt-in Android NPU runtime plugin from explicitly supplied AARs."""
import argparse
import hashlib
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path, PurePosixPath
from zipfile import ZipFile

HERE = Path(__file__).resolve().parent
ORT_VERSION = "1.29.0"
QNN_VERSION = "2.51.0"
TESTED_ORT_SHA256 = "cc4cfd72a47703aee65d8e6ce7448fa7488e3fff6556f9d6d354ec1687347cfd"
TESTED_QNN_SHA256 = "6388face1d5aa5e8958d745e5a547e92b5bec6fc332dfb1b438b1e17ffa02861"
QNN_LIBRARIES = (
    "libQnnHtp.so",
    "libQnnHtpPrepare.so",
    "libQnnSystem.so",
    "libQnnHtpV81Stub.so",
    "libQnnHtpV81Skel.so",
)
ABI = (
    "npu_init", "npu_init_profile", "npu_destroy", "npu_run",
    "npu_input_width", "npu_input_height", "npu_output_width", "npu_output_height",
    "npu_input_size", "npu_output_size", "npu_input_allocation_size",
    "npu_output_allocation_size", "npu_input_data", "npu_output_data",
    "npu_input_type", "npu_output_type", "npu_input_layout", "npu_output_layout",
    "npu_input_fd", "npu_output_fd", "npu_allocator_name",
)


def toolchain(ndk: Path) -> Path:
    prebuilt = ndk / "toolchains/llvm/prebuilt"
    host = ("windows-x86_64" if os.name == "nt" else
            "linux-x86_64" if sys.platform.startswith("linux") else "darwin-x86_64")
    if sys.platform.startswith("linux") and platform.machine().lower() in ("aarch64", "arm64"):
        host = next((candidate for candidate in ("linux-arm64", "linux-aarch64")
                     if (prebuilt / candidate).is_dir()), host)
    return prebuilt / host / "bin"


def extract_member(archive: ZipFile, name: str, destination: Path) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True)
    with archive.open(name) as source, destination.open("wb") as output:
        shutil.copyfileobj(source, output)


def extract_ort(aar: Path, headers: Path, libraries: Path) -> None:
    with ZipFile(aar) as archive:
        for entry in archive.infolist():
            path = PurePosixPath(entry.filename)
            if entry.is_dir() or not path.parts or path.parts[0] != "headers":
                continue
            if ".." in path.parts or len(path.parts) < 2:
                raise ValueError(f"Invalid header archive member: {entry.filename}")
            extract_member(archive, entry.filename, headers.joinpath(*path.parts[1:]))
        extract_member(archive, "jni/arm64-v8a/libonnxruntime.so",
                       libraries / "libonnxruntime.so")
    api_header = (headers / "onnxruntime_c_api.h").read_text(encoding="utf-8")
    if not re.search(r"^#define ORT_API_VERSION\s+29\b", api_header, re.MULTILINE):
        raise ValueError("Expected ONNX Runtime 1.29 headers (ORT_API_VERSION 29)")


def extract_qnn(aar: Path, libraries: Path, licenses: Path) -> None:
    with ZipFile(aar) as archive:
        for library in QNN_LIBRARIES:
            extract_member(archive, f"jni/arm64-v8a/{library}", libraries / library)
        extract_member(archive, "LICENSE.pdf", licenses / "Qualcomm.pdf")


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def build(args: argparse.Namespace) -> None:
    tools = toolchain(args.ndk)
    suffix = ".exe" if os.name == "nt" else ""
    compiler = tools / f"clang++{suffix}"
    nm = tools / f"llvm-nm{suffix}"
    for path in (args.ort_aar, args.qnn_aar, compiler, nm):
        if not path.is_file():
            raise FileNotFoundError(path)
    hashes = (sha256(args.ort_aar), sha256(args.qnn_aar))
    if hashes != (TESTED_ORT_SHA256, TESTED_QNN_SHA256):
        print(f"Warning: AAR fingerprints differ from tested ORT {ORT_VERSION} / QNN {QNN_VERSION}.",
              file=sys.stderr)

    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".npu-build-", dir=out) as scratch:
        work = Path(scratch)
        headers = work / "headers"
        libraries = work / "lib/arm64-v8a"
        licenses = work / "assets/licenses"
        libraries.mkdir(parents=True)
        licenses.mkdir(parents=True)
        extract_ort(args.ort_aar, headers, libraries)
        extract_qnn(args.qnn_aar, libraries, licenses)
        for filename in ("onnxruntime-LICENSE.txt", "onnxruntime-ThirdPartyNotices.txt"):
            shutil.copy2(HERE / filename, licenses / filename)

        plugin = libraries / "libdmnpu.so"
        subprocess.run([
            str(compiler), "--target=aarch64-linux-android29", "-std=c++17",
            "-O3", "-fPIC", "-shared", "-static-libstdc++", "-Wall", "-Wextra",
            "-Werror", f"-I{headers}", str(HERE / "npu_infer.cpp"),
            f"-L{libraries}", "-lonnxruntime", "-ldl", "-llog",
            "-Wl,-soname,libdmnpu.so", "-Wl,-z,max-page-size=16384",
            "-o", str(plugin),
        ], check=True)
        symbols = subprocess.run([str(nm), "--dynamic", "--defined-only", str(plugin)],
                                 check=True, capture_output=True, text=True).stdout
        exported = {line.split()[-1] for line in symbols.splitlines() if line.split()}
        missing = set(ABI) - exported
        if missing:
            raise RuntimeError("Missing NPU plugin ABI symbols: " + ", ".join(sorted(missing)))

        (work / "assets/runtime-versions.txt").write_text(
            f"Tested versions: ONNX Runtime {ORT_VERSION}; Qualcomm QNN {QNN_VERSION} (Hexagon V81)\n"
            f"ORT AAR: {args.ort_aar.name}\nSHA-256: {hashes[0]}\n"
            f"QNN AAR: {args.qnn_aar.name}\nSHA-256: {hashes[1]}\n",
            encoding="utf-8",
        )
        for directory in (libraries, licenses, work / "assets"):
            for source in directory.iterdir():
                if not source.is_file():
                    continue
                destination = out / source.relative_to(work)
                destination.parent.mkdir(parents=True, exist_ok=True)
                os.replace(source, destination)
    print(f"Built {out / 'lib/arm64-v8a/libdmnpu.so'}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ndk", required=True, type=Path)
    parser.add_argument("--ort-aar", required=True, type=Path)
    parser.add_argument("--qnn-aar", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    build(parser.parse_args())


if __name__ == "__main__":
    main()
