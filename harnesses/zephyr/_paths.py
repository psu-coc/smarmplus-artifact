"""Shared path defaults for Zephyr AuthReq harness scripts.

Override with environment variables when needed:
  ZEPHYR_BASE   Zephyr repository root (contains samples/)
  ZEPHYR_SDK    Zephyr SDK install root (contains sysroots/)
  HARNESS_ROOT  Working directory for build/capture outputs
"""
from __future__ import annotations

import os
from pathlib import Path

HERE = Path(__file__).resolve().parent
ARTIFACT_ROOT = HERE.parents[1]  # smarmplus-artifact/


def zephyr_base() -> Path:
    env = os.environ.get("ZEPHYR_BASE")
    if env:
        return Path(env).resolve()
    # Default: sibling west workspace expected by reproduce instructions.
    return Path("../zephyr-workspace/zephyr").resolve()


def zephyr_sdk() -> Path:
    env = os.environ.get("ZEPHYR_SDK")
    if env:
        return Path(env).resolve()
    return Path("../zephyr-sdk-0.16.5").resolve()


def openocd_bin() -> str:
    return str(zephyr_sdk() / "sysroots/x86_64-pokysdk-linux/usr/bin/openocd")


def openocd_scripts() -> str:
    return str(zephyr_sdk() / "sysroots/x86_64-pokysdk-linux/usr/share/openocd/scripts")


def harness_root(subdir: str = ".") -> Path:
    """Writable output root (raw/, logs/, artifacts/, builds/)."""
    env = os.environ.get("HARNESS_ROOT")
    if env:
        return Path(env).resolve() / subdir if subdir != "." else Path(env).resolve()
    return (HERE / "work" / subdir).resolve() if subdir != "." else (HERE / "work").resolve()
