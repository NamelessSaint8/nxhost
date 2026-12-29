# The env every port and Prepare child gets; the process environment is never written (HARD-06).
# D-18: DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 and a UTF-8 LANG make libicu irrelevant (a minimal Linux has none, and .NET aborts without it).
# DOTNET_ROOT is dotnet's real root (hosttools.dotnet_root) and leads PATH, because upstream's build_nx_extract finds dotnet through this env's PATH.
import os
from pathlib import Path

from porter import hosttools, paths, probe


def tool_path(path, ndk=None):
    """PATH for the tools a port's scripts start by name (spirv-opt, spirv-val, glslangValidator): the given PATH, then the known places a Finder or desktop-menu launch
    hides, then the NDK's own SPIRV-Tools. An installed one comes first: the NDK's v2022.4 fails on some compute shaders and gives other bytes than the recipes expect"""
    own = [str(Path(ndk) / 'shader-tools' / probe.host_folder(ndk))] if ndk else []
    return os.pathsep.join(filter(None, [path, *(os.path.dirname(p) for p in hosttools.known('spirv-opt')), *own]))


def dotnet(dotnet, jobs, base=None, ndk=None):
    e = dict(os.environ if base is None else base)
    root = str(hosttools.dotnet_root(dotnet))
    e.update(PATH=tool_path(os.pathsep.join([root, e.get('PATH', '')]), ndk), DOTNET_ROOT=root, J=str(jobs), PYTHONIOENCODING='utf-8', PYTHONUTF8='1', DOTNET_CLI_TELEMETRY_OPTOUT='1',
             NUGET_PACKAGES=str(paths.user_dir() / 'nuget'), DOTNET_SYSTEM_GLOBALIZATION_INVARIANT='1')
    e.setdefault('LANG', 'C.UTF-8')
    return e
