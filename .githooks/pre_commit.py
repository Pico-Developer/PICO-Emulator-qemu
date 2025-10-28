#!/usr/bin/env python3

"""Copyright 2024 ByteDance Ltd.

SPDX-License-Identifier: Apache-2.0
"""

import argparse
import collections
import enum
import os
import pathlib
import platform
import shutil
import subprocess
import sys
import tempfile

_new_line_ = os.linesep
def _find_parent_dir_has_subdirs(curr_dir, subdirs):
    found = True
    for subdir in subdirs:
        dir_to_test = os.path.join(curr_dir, subdir)
        if not os.path.isdir(dir_to_test):
            found = False
            break
    if found:
        return curr_dir
    parent_dir = os.path.dirname(curr_dir)
    if parent_dir == curr_dir:
        return None
    return _find_parent_dir_has_subdirs(parent_dir, subdirs)

def _find_source_root_impl(curr_dir):
    return _find_parent_dir_has_subdirs(curr_dir, ['.repo', 'prebuilts'])

def _find_source_root():
    # the script directory should be where pre-commit is located
    script_directory = os.path.dirname(os.path.abspath(__file__))
    abs_path = os.path.abspath(script_directory)
    src_root = _find_source_root_impl(abs_path)
    return src_root

def _form_directories(rel_file_path):
    assert len(rel_file_path) != 0, 'file name is empty'
    assert os.path.isabs(rel_file_path) is False, \
        f'"{rel_file_path}" must be a relative path'
    rel_file_path_copy = str(rel_file_path)
    tokens = []
    while True:
        if len(rel_file_path_copy) == 0:
            break
        tokens = [os.path.basename(rel_file_path_copy)] + tokens
        parent_dir = os.path.dirname(rel_file_path_copy)
        rel_file_path_copy = parent_dir
    return tokens

"""
LLVM should be built and installed at the following directory:
  prebuilts/clang/host/<system>-<arch>/
where <system> is "darwin", "linux", or "windows" and
<arch> is "aarch64" or "x86_64"
"""
def _get_system_and_arch():
    try:
        return _get_system_and_arch.os, _get_system_and_arch.arch
    except AttributeError:
        system = platform.system().lower()
        machine = platform.machine().lower()
        system_map_pairs = {
            'linux': 'linux',
            'windows': 'windows',
            'darwin': 'darwin',
        }
        machine_map_pairs = {
            'x86_64': 'x86_64',
            'amd64': 'x86_64',
            'arm64': 'aarch64',
            'aarch64': 'aarch64',
        }
        return_nil = lambda : None
        system_map = collections.defaultdict(return_nil, system_map_pairs)
        machine_map = collections.defaultdict(return_nil, machine_map_pairs)
        os_alias = system_map[system]
        arch_alias = machine_map[machine]
        if os_alias is None:
            print(system + ' is an unknown system',
                  file=sys.stderr)
        if arch_alias is None:
            print(machine + ' is not an unknown arch',
                  file=sys.stderr)
        _get_system_and_arch.os, _get_system_and_arch.arch = \
            os_alias, arch_alias
        return os_alias, arch_alias

class CodingStyleFormatType(enum.Enum):
    UNCHANGED = 0
    QEMU = 1
    ANDROID = 2
    GOOGLE = 3

def _is_android_third_party(dir_list_to_file):
    if len(dir_list_to_file) < 2:
        return False
    if dir_list_to_file[0] != 'android':
        return False
    return dir_list_to_file[1] == 'third_party'

def _is_android(dir_list_to_file):
    if len(dir_list_to_file) == 0:
        return False
    if dir_list_to_file[0] == 'android-qemu2-glue':
        return True
    return dir_list_to_file[0] == 'android'

def _get_external_qemu_coding_style(rel_file_path):
    dir_sequence_to_file = _form_directories(rel_file_path)
    if _is_android_third_party(dir_sequence_to_file):
        return CodingStyleFormatType.UNCHANGED
    if _is_android(dir_sequence_to_file):
        return CodingStyleFormatType.ANDROID
    return CodingStyleFormatType.QEMU

def _get_coding_style(rel_file_path):
    extension = pathlib.Path(rel_file_path).suffix
    may_convert_list = ['.cc', '.c', '.cpp', '.h', '.hpp', '.hh']
    if extension not in may_convert_list:
        return CodingStyleFormatType.UNCHANGED
    return _get_external_qemu_coding_style(rel_file_path)

def _get_files_from_gitdiff(git_diff_args):
    git_diff_cmd = ' '.join(['git diff'] + git_diff_args)
    result = subprocess.run(git_diff_cmd, shell=True, capture_output=True,
                            text=True, check=False)
    if result.returncode != 0:
        print(f'Error in getting file list: {_new_line_}{result.stderr}')
        return None
    return result.stdout.strip().splitlines()

def _get_changed_file_list(is_on_commit):
    staged_file_list = _get_files_from_gitdiff(['--name-only', '--cached'])
    if staged_file_list is None:
        return None
    unstaged_file_list = _get_files_from_gitdiff(['--name-only'])
    if unstaged_file_list is None:
        return None
    # List( set(L1) U set(L2) )
    tracked_files = list(set(staged_file_list).union(set(unstaged_file_list)))
    if not is_on_commit:
        return tracked_files
    assert len(tracked_files) == 0, \
        'To run this on HEAD, the working copy should be empty'
    git_diff_args = ['-r', 'HEAD^..HEAD', '--name-only']
    changed_files = _get_files_from_gitdiff(git_diff_args)
    return changed_files

def _prebuilts_path():
    src_root = _find_source_root()
    path_to_prebuilts = [src_root, 'prebuilts']
    return path_to_prebuilts

def _clang_path():
    system, arch = _get_system_and_arch()
    if arch == 'x86_64':
        arch = 'x86'
    platform = f'{system}-{arch}'
    path_to_git_clang = _prebuilts_path() + ['clang', 'host', platform]
    path_to_git_clang += ['clang-stable']
    return path_to_git_clang

def _clang_format_path():
    path_in_list = _clang_path()
    path_in_list += ['share', 'clang']
    return path_in_list

def _clang_format_diff_py_bin():
    path_to_git_clang = _clang_format_path()
    path_to_git_clang += ['clang-format-diff.py']
    exec_bin = os.path.join(*path_to_git_clang)
    return exec_bin

def _add_path_env(env, new_path):
    if 'PATH' not in env:
        env['PATH'] = ''
    env['PATH'] = env['PATH'] + os.pathsep + new_path
    return env

def _python_in_prebuilts():
    prebuilts_dir = _prebuilts_path()
    os_alias, arch_alias = _get_system_and_arch()
    if arch_alias == 'x86_64':
        arch_alias = 'x86'
    exec_bin_name = 'python3'
    if os_alias == 'windows':
        exec_bin_name = 'python.exe'
        if arch_alias != 'x86':
            # not in prebuilts. the user must set one
            assert shutil.which(exec_bin_name), \
                f'Please install {exec_bin_name}'
            return [exec_bin_name]
    if os_alias == 'darwin':
        arch_alias = 'x86' # use the universal binary

    python_dir = prebuilts_dir + ['python', '-'.join([os_alias, arch_alias])]
    if os_alias != 'windows':
        python_dir += ['bin']
    python_dir += [exec_bin_name]
    return python_dir

# if not exists, creates a symlink to the latest build dir
def _ensure_clang_stable_exists(clang_stable_path):
    os_alias, _ = _get_system_and_arch()
    assert os_alias.lower() == 'windows'
    if os.path.isdir(clang_stable_path):
        return True
    clang_path = os.path.dirname(clang_stable_path)
    entries = os.listdir(clang_path)
    clang_build_subdirs = []
    for entry in entries:
        candidate = os.path.join(clang_path, entry)
        if not os.path.isdir(candidate):
            continue
        if entry.startswith('clang-r'):
            clang_build_subdirs.append(candidate)
    assert len(clang_build_subdirs) > 0, \
        f'{clang_path} must have a clang build'
    clang_build_subdirs.sort(reverse=True)
    for build_dir in clang_build_subdirs:
        if not os.path.isdir(build_dir):
            continue
        os.symlink(build_dir, clang_stable_path,
                   target_is_directory=True)
        if os.path.isdir(clang_stable_path):
            return True
    return False

"""
$ git diff --no-color -U0 $file_path | clang-format-diff.py -p1 -style=file

This will return 0 in any case. However, if stdout is not empty,
there should be codes to be fixed
"""
def _run_git_clang_format_on_file(file_path, from_git_hook, on_commit):
    git_diff = ['git', 'diff', '-U0', '--no-color']
    if on_commit:
        git_diff += ['-r', 'HEAD^..HEAD']
    else:
        git_diff += ['-r', 'HEAD']
    git_diff += [file_path]

    os_alias, _ = _get_system_and_arch()
    if os_alias.lower() != 'windows':
        clang_format_bin = _clang_path() + ['bin', 'clang-format']
    else:
        clang_stable_path = os.path.join(*_clang_path())
        assert _ensure_clang_stable_exists(clang_stable_path), \
            f'Failed to create a symbolic link at {clang_stable_path}'
        clang_format_bin = _clang_path() + ['clang-format.exe']
        if not os.path.isfile(os.path.join(*clang_format_bin)):
            # depending on versions, (i.e. upstream)
            # clang-format.exe is either in */bin or */
            clang_format_bin = clang_format_bin[:-1]
            clang_format_bin += ['bin', 'clang-format.exe']
    clang_format_bin_path = os.path.join(*clang_format_bin)
    assert os.path.isfile(clang_format_bin_path), \
        f'clang-format(.exe) does not exist in {clang_format_bin_path}'
    clang_format_py = _clang_format_diff_py_bin()
    python_prebuilt_bin = _python_in_prebuilts()
    clang_cmd = [os.path.join(*python_prebuilt_bin), clang_format_py]
    clang_cmd += ['-p1']
    clang_cmd += ['-binary', os.path.join(*clang_format_bin)]
    clang_cmd += ['-style', 'file']
    if not from_git_hook:
        clang_cmd += ['-i']
    print('Running the following commands...', file=sys.stderr)
    print('  ', ' '.join(git_diff), ' | \\', file=sys.stderr)
    print('    ', ' '.join(clang_cmd), file=sys.stderr)
    try:
        clang_format_dir_path = os.path.join(*_clang_format_path())
        new_clang_env = _add_path_env(os.environ.copy(),
                                      clang_format_dir_path)
        with subprocess.Popen(git_diff, stdout=subprocess.PIPE) as \
             git_diff_proc, \
             subprocess.Popen(clang_cmd, env=new_clang_env,
                              stdin = git_diff_proc.stdout,
                              stdout=subprocess.PIPE) as clang_proc:
            git_diff_proc.stdout.close()
            out, err = clang_proc.communicate()
            return clang_proc.returncode, out, err
    except subprocess.CalledProcessError as e:
        print(f'Error executing command: {e}', file=sys.stderr)
        sys.exit(2)
    return None, None, None

def _get_locale():
    lang = os.getenv('LANG')
    if lang is None:
        lang = 'utf-8'
    try:
        b' '.decode(lang)
    except LookupError as _:
        lang = 'utf-8'
    return lang

def _find_project_root(script_directory):
    return _find_parent_dir_has_subdirs(script_directory, ['.git'])

def _process_forwarded_bytes(message_in_bytes):
    return message_in_bytes.decode(_get_locale()).strip(_new_line_)

_guide_modified_message=\
"""
Some unstaged and/or staged file are modified. Consider running git status.
"""

_githook_guide_message=\
"""
WARNING:
  The staged and/or unstaged codes do not comply with coding style guide.
  Please, consider runnning ./tools/pre_commit.py at the top of your git
  repository top directory (e.g. external/qemu)
"""

def _handle_android_style(file_to_diff, is_git_hook, work_on_commit):
    ret, out, err = _run_git_clang_format_on_file(file_to_diff,
                                                  is_git_hook,
                                                  work_on_commit)
    changed = False
    # when there is diff,
    # some versions return non-zero and prints in stdout
    # some versions return 0 but prints in stdout
    if ret != 0:
        changed = True
        if err is not None:
            print(_process_forwarded_bytes(err), file=sys.stderr)
        if out is not None:
            print(_process_forwarded_bytes(out), file=sys.stderr)
        return changed
    if len(out) != 0:
        changed = True
        print(_process_forwarded_bytes(out), file=sys.stderr)
    return changed

def _handle_qemu_style(file_to_diff, is_git_hook, work_on_commit):
    temp_file_name = None
    with tempfile.NamedTemporaryFile(delete=False, mode='w', \
                                     encoding=_get_locale()) \
                                     as temp_diff_file:
        temp_file_name = temp_diff_file.name
        git_diff_cmd = ['git', 'diff', '-r']
        if not is_git_hook and work_on_commit:
            git_diff_cmd += ['HEAD^..HEAD']
        else:
            git_diff_cmd += ['HEAD']
        git_diff_cmd += [file_to_diff]
        print('Running the following commands...', file=sys.stderr)
        print('  ', ' '.join(git_diff_cmd), ' > ', temp_file_name,
              file=sys.stderr)
        try:
            with subprocess.Popen(git_diff_cmd, stdout=temp_diff_file,
                                  stderr=subprocess.PIPE, text=True) \
                                  as git_diff_proc:
                git_diff_proc.communicate()
        except subprocess.CalledProcessError as e:
            print(f'Error: {e}', file=sys.stderr)
            if os.path.isfile(temp_diff_file):
                os.remove(temp_diff_file)
            sys.exit(3)
    try:
        src_root = _find_source_root()
        path_to_checkpatch_pl = os.path.join(src_root, 'external', 'qemu',
                                             'scripts', 'checkpatch.pl')
        if not os.path.isfile(path_to_checkpatch_pl):
            print(f'checkpatch.pl is expected to exist {path_to_checkpatch_pl}'
                  ', however, it does not.', file=sys.stderr)
            sys.exit(3)
        assert os.path.isfile(temp_file_name)
        checkpath_pl_cmd = [path_to_checkpatch_pl, '--no-tree', '--no-signoff',
                            temp_file_name]
        os_alias, _ = _get_system_and_arch()
        if os_alias.lower() == 'windows':
            assert shutil.which('perl'), 'Please install perl'
            checkpath_pl_cmd = ['perl'] + checkpath_pl_cmd
        print('Running the following commands...', file=sys.stderr)
        print('  ', ' '.join(checkpath_pl_cmd), file=sys.stderr)

        result = subprocess.run(' '.join(checkpath_pl_cmd), shell=True,
                                capture_output=True, text=True, check=False)
        if result.returncode != 0:
            print(result.stdout, file=sys.stderr)
            print(result.stderr, file=sys.stderr)
            return True
    except subprocess.CalledProcessError as e:
        print(f'Error: {e}', file=sys.stderr)
        sys.exit(4)
    finally:
        os.remove(temp_file_name)
    return False

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description='Do not use')
    parser.add_argument('--git-hook', '-g', action='store_true',
                        default=False,
                        help='From git hook, do not enable')
    parser.add_argument('--on-commit', '-c', action='store_true',
                        default=False,
                        help='Apply to working dir or HEAD')
    args = parser.parse_args()
    script_directory = os.path.dirname(os.path.abspath(__file__))
    src_root = _find_source_root()
    if src_root is None:
        print('Failed to find the root of the source tree',
              file=sys.stderr)
        sys.exit(3)
    project_dir = _find_project_root(script_directory)
    assert project_dir, 'Failed to find the project directory'
    os.chdir(project_dir)
    system, _ = _get_system_and_arch()

    changed_files = _get_changed_file_list(args.on_commit)
    file_handlers = {
        CodingStyleFormatType.ANDROID: _handle_android_style,
        CodingStyleFormatType.QEMU: _handle_qemu_style,
    }
    affected_files = []
    for staged_file in changed_files:
        coding = _get_coding_style(staged_file)
        if coding not in file_handlers:
            continue
        if (file_handlers[coding])(staged_file, args.git_hook, args.on_commit):
            affected_files.append(staged_file)
        print('', file=sys.stderr)
    if len(affected_files) > 0:
        if not args.git_hook:
            print(_guide_modified_message, file=sys.stderr)
        else:
            print(_githook_guide_message, file=sys.stderr)
        print('Non-compliant files are:', file=sys.stderr)
        for affected_file in affected_files:
            print('    ', affected_file, file=sys.stderr)
        print('', file=sys.stderr)
        sys.exit(10)
