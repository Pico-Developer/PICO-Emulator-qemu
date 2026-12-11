# Copyright 2022 - The Android Open Source Project
#
# Licensed under the Apache License, Version 2.0 (the',  help='License');
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an',  help='AS IS' BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
import json
import logging
import os
import platform
import subprocess
from collections import UserDict
from pathlib import Path


class BaseEnvironment(UserDict):
    def __init__(self, aosp: Path, release_patch: str = None):
        print(f"BaseEnvironment release_patch={release_patch}")
        custom_path = str(
            aosp
            / "external"
            / "qemu"
            / "android"
            / "third_party"
            / "chromium"
            / "depot_tools"
        )
        if platform.system() == "Darwin" and str(release_patch) == "1":
            new_path = os.environ.get("PATH", "") + os.pathsep + custom_path
            print(f"BaseEnvironment use Darwin release PATH branch: PATH + custom_path:{new_path}")
        else:
            new_path = custom_path + os.pathsep + os.environ.get("PATH", "")
            print(f"BaseEnvironment use default PATH branch: custom_path + PATH:{new_path}")



        env = {"PATH": new_path}
        if release_patch is not None:
            env["ENV_VERSION_IS_RELEASE"] = str(release_patch)
            print(f"BaseEnvironment set ENV_VERSION_IS_RELEASE={env['ENV_VERSION_IS_RELEASE']}")

        super().__init__(env)


class PosixEnvironment(BaseEnvironment):
    def __init__(self, aosp: Path, release_patch: str = None):
        super().__init__(aosp, release_patch)


class VisualStudioNotFoundException(Exception):
    pass


class VisualStudioMissingVarException(Exception):
    pass


class VisualStudioNativeWorkloadNotFoundException(Exception):
    pass


class WindowsEnvironment(BaseEnvironment):
    def __init__(
        self, aosp: Path, visual_studio_version: str, release_patch: str = None
    ):
        assert platform.system() == "Windows"
        super().__init__(aosp, release_patch)
        self.visual_studio_version = visual_studio_version
        for key in os.environ:
            self[key.upper()] = os.environ[key]

        vs = self._visual_studio()
        env_lines = subprocess.check_output(
            [vs, "&&", "set"], encoding="utf-8"
        ).splitlines()
        for line in env_lines:
            if "=" in line:
                key, val = line.split("=", 1)
                # Variables in windows are case insensitive, but not in python dict!
                self[key.upper()] = val

        if not "VSINSTALLDIR" in self:
            raise VisualStudioMissingVarException("Missing VSINSTALLDIR in environment")

        if not "VCTOOLSINSTALLDIR" in self:
            raise VisualStudioMissingVarException(
                "Missing VCTOOLSINSTALLDIR in environment"
            )

    def _visual_studio(self):
        """Finds the visual studio installation

        Raises:
            VisualStudioNotFoundException: When visual studio was not found
            VisualStudioNativeWorkloadNotFoundException: When the native workload was not found

        Returns:
            _type_: _description_
        """
        prgrfiles = Path(os.getenv("ProgramFiles(x86)", r"C:\Program Files (x86)"))
        res = subprocess.check_output(
            [
                str(
                    prgrfiles / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
                ),
                "-requires",
                "Microsoft.VisualStudio.Workload.NativeDesktop",
                "-sort",
                "-format",
                "json",
                "-utf8",
                "-version",
                self.visual_studio_version,
            ]
        )
        vsresult = json.loads(res)
        logging.info("Discovered: %s", vsresult)
        if len(vsresult) == 0:
            raise VisualStudioNativeWorkloadNotFoundException(
                f"No visual studio with the native desktop load available for version '{self.visual_studio_version}'."
            )

        for install in vsresult:
            logging.debug("Considering %s", install["displayName"])
            candidates = list(Path(install["installationPath"]).glob("**/vcvars64.bat"))

            if len(candidates) > 0:
                return candidates[0].absolute()

        # Oh oh, no visual studio..
        raise VisualStudioNotFoundException(
            "Unable to detect a visual studio installation with the native desktop workload."
        )


ENVIRONMENT = None


def get_default_environment(
    aosp: Path, visual_studio_version: str, release_patch: str = None
):
    global ENVIRONMENT

    if ENVIRONMENT is None:
        if platform.system() == "Windows":
            ENVIRONMENT = WindowsEnvironment(
                aosp, visual_studio_version, release_patch
            )
        else:
            ENVIRONMENT = PosixEnvironment(aosp, release_patch)

    return ENVIRONMENT
