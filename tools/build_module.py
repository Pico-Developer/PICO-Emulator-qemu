#!/usr/bin/env python3

import argparse
import json
import os
import shutil
import subprocess
import sys

def _check_cwd():
    curr_dir = os.getcwd()
    err_msg = 'Please cd to external/qemu and run this script again'
    assert os.path.basename(curr_dir) == 'qemu', err_msg
    parent_dir = os.path.dirname(curr_dir)
    assert len(parent_dir) > 0 and os.path.basename(parent_dir) == 'external', \
        err_msg

def _has_clang_format():
    try:
        return _has_clang_format.found
    except AttributeError:
        _has_clang_format.found = shutil.which('clang-format')
    return _has_clang_format()

def _get_compile_commands_json(obj_dir):
    assert os.path.isdir(obj_dir), f'{obj_dir} does not exist'
    compile_commands_json = 'compile_commands.json'
    json_abs_path = os.path.join(obj_dir, compile_commands_json)
    assert os.path.isfile(json_abs_path), f'{json_abs_path} does not exist'
    return json_abs_path

def _get_locale():
    lang = os.getenv('LANG')
    if lang is None:
        lang = 'utf-8'
    try:
        b' '.decode(lang)
    except LookupError as _:
        lang = 'utf-8'
    return lang

def _get_in_memory_json(json_file_path):
    in_memory_json = None
    try:
        with open(json_file_path, encoding=_get_locale()) as json_file:
            in_memory_json = json.load(json_file)
    except FileNotFoundError as ef:
        print(ef)
    except json.JSONDecodeError as ej:
        print(ej)
    finally:
        assert in_memory_json is not None
    return in_memory_json

def _search_entry(json_in_mem, search_key, is_substr):
    result = []
    def file_path_match(f, search_space):
        if not search_space.endswith(f):
            return False
        return os.path.basename(search_space) == os.path.basename(f)
    def substr_match(key, search_space):
        return key in search_space
    for entry in json_in_mem:
        if 'file' not in entry:
            assert False
        if not is_substr and not file_path_match(search_key, entry['file']):
            continue
        if is_substr and not substr_match(search_key, entry['file']):
            continue
        result.append(entry)
    return result

def _process_command(orig_cmd, src_file, is_compile):
    # replace -o X with -o outfile
    # replace -c with -E
    orig_cmd_args = orig_cmd.split(' ')
    args_list = []
    replace_with_outfile = False
    outfile = _default_compile_out_file(src_file)
    if not is_compile:
        outfile = _default_preprocess_out_file(src_file)
    for arg in orig_cmd_args:
        if len(arg) == 0:
            continue
        token = arg
        try:
            if replace_with_outfile:
                token = outfile
                replace_with_outfile = False
                continue
            if arg == '-c' and not is_compile:
                token = '-E'
                continue
            if arg == '-o':
                replace_with_outfile = True
                continue
        finally:
            args_list.append(token)
    return ' '.join(args_list)

def _process(json_entry, src_file, is_compile):
    orig_command = json_entry['command']
    if is_compile:
        json_entry['compile_command'] = \
            _process_command(orig_command, src_file, is_compile)
        json_entry['compiled'] = _default_compile_out_file(src_file)
    else:
        json_entry['preprocess_command'] = \
            _process_command(orig_command, src_file, is_compile)
        json_entry['preprocessed'] = _default_preprocess_out_file(src_file)

def _default_preprocess_out_file(src_file):
    curr_dir = os.getcwd()
    return os.path.join(curr_dir, os.path.basename(src_file) + '.i')

def _default_compile_out_file(src_file):
    curr_dir = os.getcwd()
    return os.path.join(curr_dir, os.path.basename(src_file) + '.module.o')

def _run_command(cmd, verbose):
    if verbose:
        print('Running the following command:')
        print('    ', cmd)
    return subprocess.run(cmd, shell=True, capture_output=True, text=True,
                          check=False)

def _log(cmd, err_msg, result):
    if result.returncode == 0:
        print(result.stdout)
        return
    print(result.stderr, file=sys.stderr)
    print(f'Failed with {result.returncode}: {err_msg}', file=sys.stderr)
    print(f'Failed command was: "{cmd}"', file=sys.stderr)

_help_msg='''A tool to preprocesse or compile a source file

Note that preprocessing requires the exact set of -I options, which is hard
to figure out. This tool reads the compile_commands.json and creates the
preprocessed file.

E.g. cd external/qemu; ./tools/build_module.py --verbose -E \\
         EGL/EglOsApi_glx.cpp
E.g. cd external/qemu; ./tools/build_module.py --verbose -c \\
         EGL/EglOsApi_glx.cpp

a.cpp.i is the preprocessed file. You need clang-format to see a cleanly
indented a.cpp.i
'''

_parser = argparse.ArgumentParser()

def _custom_help():
    print(_help_msg)
    print('')
    _parser.old_help()

def _run_compiler_driver(entry_to_process, cmd_str, file_name, verbose):
    file_name = entry_to_process['file']
    ret_code = 0
    try:
        old_curr_dir = os.getcwd()
        os.chdir(entry_to_process['directory'])
        cmd = _run_command(cmd_str, verbose)
        if cmd.returncode != 0:
            ret_code = cmd.returncode
        if verbose:
            _log(cmd_str, f'Compiling {file_name}', cmd)
    finally:
        os.chdir(old_curr_dir)
    if ret_code != 0:
        print(f'{cmd_str} failed with code {ret_code}')
    return ret_code

def _main():
    _check_cwd()
    obj_dir = os.path.join(os.getcwd(), 'objs')
    json_file_path = _get_compile_commands_json(obj_dir)
    _parser.add_argument('-v', '--verbose', dest='verbose', action='store_true',
                         default=False, help='verbose mode')
    _parser.add_argument('-s', '--substr', action='store_true', default=False,
                         help='The positional arg is a file or substring')
    _parser.add_argument('-E', '--preprocess', action='store_true',
                         default=False,
                         help='preprocess or not')
    _parser.add_argument('-c', '--compile', action='store_true',
                         default=False,
                         help='compile or not')
    _parser.add_argument('src_file_or_search_key', nargs='?',
                         help='source files or search pattern')
    _parser.old_help = _parser.print_help
    _parser.print_help = _custom_help
    args = _parser.parse_args()
    if not args.compile and not args.preprocess:
        args.preprocess = True
    in_mem_json = _get_in_memory_json(json_file_path)
    search_key = args.src_file_or_search_key
    entries_to_preprocess = _search_entry(in_mem_json, search_key, args.substr)
    if not entries_to_preprocess:
        mode = 'path to file'
        if args.substr:
            mode = 'substring pattern in the absolute file path'
        print(f'{search_key} as a {mode} was not found.', file=sys.stderr)
        return 3
    if len(entries_to_preprocess) > 1:
        # maybe extend this later
        print('One file at a time, please. Candidates are:')
        for entry in entries_to_preprocess:
            print(entry['file'])
        return 5
    for entry_to_process in entries_to_preprocess:
        src_file = os.path.basename(entry_to_process['file'])
        if args.compile:
            _process(entry_to_process, src_file, True)
        if args.preprocess:
            _process(entry_to_process, src_file, False)

        file_name = entry_to_process['file']
        verbose = args.verbose

        if verbose:
            print(f'Handling {file_name}...')
            print('')
            print(json.dumps(entry_to_process, indent=4))
            print('')
        if args.compile:
            compile_cmd_str = entry_to_process['compile_command']
            rc = _run_compiler_driver(entry_to_process, compile_cmd_str,
                                      file_name, verbose)
            if rc != 0:
                return rc
        if args.preprocess:
            preprocess_cmd_str = entry_to_process['preprocess_command']
            rc = _run_compiler_driver(entry_to_process, preprocess_cmd_str,
                                      file_name, verbose)
            if rc != 0:
                return rc
        if 'preprocessed' in entry_to_process:
            clang_format_cmd_args = ['clang-format', '-i', '-style=Chromium',
                                     entry_to_process['preprocessed']]
            _run_command(' '.join(clang_format_cmd_args), False)
    if not _has_clang_format():
        print('Warning: clang-format is missing, so the output will look ugly.',
              file=sys.stderr)
    return 0

if __name__ == '__main__':
    sys.exit(_main())
else:
    print('Please do not import preprocess.', file=sys.stderr)
    sys.exit(30)
