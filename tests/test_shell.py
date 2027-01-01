#!/usr/bin/env python3
"""Tests for TinyShell. Standard library only: python3 tests/test_shell.py"""
import os
import pty
import re
import select
import signal
import subprocess
import tempfile
import time
import unittest

SHELL = os.path.abspath(os.environ.get("TINYSHELL", "build/tinyshell"))
PROMPT = "TinyShell> "


class NonInteractive(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = os.path.realpath(tmp.name)

    def sh(self, script):
        return subprocess.run([SHELL, "-c", script], cwd=self.dir, text=True,
                              capture_output=True, timeout=20)

    def check(self, script, out, status=0):
        r = self.sh(script)
        self.assertEqual((r.stdout, r.stderr, r.returncode), (out, "", status))

    def read(self, name):
        with open(os.path.join(self.dir, name)) as f:
            return f.read()

    def test_simple_command(self):
        self.check("echo hello world", "hello world\n")

    def test_exit_status(self):
        self.check("false\necho $?\ntrue\necho $?", "1\n0\n")
        self.check("sh -c 'exit 7'", "", 7)
        self.check("sh -c 'kill -9 $$'", "", 137)
        self.check("exit 3\necho no", "", 3)
        self.check("false\nexit", "", 1)

    def test_command_not_found(self):
        r = self.sh("no-such-command")
        self.assertEqual(r.returncode, 127)
        self.assertIn("command not found", r.stderr)
        self.assertEqual(self.sh("./missing").returncode, 127)
        self.assertEqual(self.sh("/").returncode, 126)

    def test_quotes(self):
        self.check("echo 'a  b' \"c | d\" e\\ f", "a  b c | d e f\n")
        self.check("printf '[%s]' '' a\"b\"'c'", "[][abc]")
        self.check("echo '$?' \"$?\" \\$?", "$? 0 $?\n")
        self.check("echo a # comment", "a\n")

    def test_pipelines(self):
        self.check("printf 'b\\na\\nb\\n' | sort | uniq | wc -l | tr -d ' '", "2\n")
        self.check("echo a|cat", "a\n")
        self.check("false | true", "")
        self.check("true | false", "", 1)

    def test_pipeline_ends_when_reader_exits(self):
        self.check("yes | head -n 1", "y\n")

    def test_long_pipeline(self):
        self.check("echo x" + " | cat" * 200, "x\n")

    def test_redirections(self):
        self.check("echo one > f\necho two >> f\ncat < f | sort -r > g", "")
        self.assertEqual(self.read("f"), "one\ntwo\n")
        self.assertEqual(self.read("g"), "two\none\n")
        self.check("sh -c 'echo err >&2' 2> e", "")
        self.assertEqual(self.read("e"), "err\n")
        self.check("echo 2>e", "\n")

    def test_redirection_of_builtin_is_undone(self):
        self.check("help > h\necho back", "back\n")
        self.assertIn("builtins", self.read("h"))

    def test_redirection_error(self):
        r = self.sh("cat < missing\necho $?")
        self.assertEqual(r.stdout, "1\n")
        self.assertIn("missing", r.stderr)

    def test_cd(self):
        os.mkdir(os.path.join(self.dir, "sub"))
        self.check("cd sub\npwd\ncd -",
                   f"{self.dir}/sub\n{self.dir}\n")
        self.assertEqual(self.sh("cd missing").returncode, 1)
        self.check("cd / | cat\npwd", self.dir + "\n")

    def test_syntax_errors(self):
        for line in ("| cat", "echo a |", "echo >", "echo > | cat", "&", "echo 'a",
                     "a && b", "a || b", "a ; b", "a & b", "echo \\", "> f"):
            with self.subTest(line=line):
                r = self.sh(line)
                self.assertEqual(r.returncode, 2)
                self.assertIn("syntax error", r.stderr)
        self.assertEqual(os.listdir(self.dir), [])

    def test_long_line(self):
        word = "x" * 50000
        self.check("echo " + word, word + "\n")
        self.check("echo" + " a" * 5000, " ".join(["a"] * 5000) + "\n")

    def test_script_on_stdin_is_shared_with_commands(self):
        script = "sh -c 'read x; echo got $x'\ndata\necho end\n"
        r = subprocess.run([SHELL], input=script, text=True,
                           capture_output=True, timeout=20)
        self.assertEqual((r.stdout, r.stderr), ("got data\nend\n", ""))

    def test_no_descriptor_leak(self):
        r = self.sh("true | true | true\necho a > f\nhelp > f\nls /proc/self/fd | wc -l")
        self.assertEqual(r.stdout.strip(), "4")  # 0, 1, 2 and the directory itself


class Interactive(unittest.TestCase):
    """Job control, on a real pseudo-terminal."""

    def setUp(self):
        self.pid, self.fd = pty.fork()
        if self.pid == 0:
            os.execv(SHELL, [SHELL])
        self.addCleanup(self.stop)
        self.wait_for(re.escape(PROMPT))

    def stop(self):
        try:
            os.kill(self.pid, signal.SIGKILL)
            os.waitpid(self.pid, 0)
        except (ProcessLookupError, ChildProcessError):
            pass
        os.close(self.fd)

    def wait_for(self, pattern, timeout=20):
        text, end = "", time.monotonic() + timeout
        while not re.search(pattern, text):
            left = end - time.monotonic()
            if left <= 0 or not select.select([self.fd], [], [], left)[0]:
                self.fail(f"no {pattern!r} in {text!r}")
            text += os.read(self.fd, 4096).decode()
        return text

    def send(self, text):
        os.write(self.fd, text.encode())

    def run_line(self, line):
        self.send(line + "\n")
        return self.wait_for(re.escape(PROMPT) + "$")

    def start(self, command):
        """Start a foreground command and wait until it owns the terminal."""
        self.send(command + "\n")
        end = time.monotonic() + 20
        while os.tcgetpgrp(self.fd) == self.pid:
            if time.monotonic() > end:
                self.fail("command did not get the terminal")
            time.sleep(0.01)
        time.sleep(0.1)

    def test_ctrl_c_kills_only_the_job(self):
        self.start("sleep 100")
        self.send("\x03")
        self.wait_for(re.escape(PROMPT) + "$")
        self.assertIn("130", self.run_line("echo $?"))

    def test_ctrl_c_kills_whole_pipeline(self):
        self.start("sleep 100 | sleep 100 | cat")
        self.send("\x03")
        self.wait_for(re.escape(PROMPT) + "$")
        self.assertNotIn("sleep", self.run_line("jobs").split("\n", 1)[1])

    def test_stop_bg_fg(self):
        self.start("sleep 100 | cat")
        self.send("\x1a")
        self.assertIn("[1]+ Stopped  sleep 100 | cat",
                      self.wait_for(re.escape(PROMPT) + "$"))
        self.assertIn("[1]+ sleep 100 | cat &", self.run_line("bg %1"))
        self.assertRegex(self.run_line("jobs"), r"\[1\] \d+ Running")
        self.start("fg %1")
        self.send("\x03")
        self.wait_for(re.escape(PROMPT) + "$")
        self.assertIn("no such job", self.run_line("fg %1"))

    def test_background_job_reports_done(self):
        self.assertRegex(self.run_line("sleep 0.1 &"), r"\[1\] \d+")
        time.sleep(0.5)
        self.assertIn("[1]+ Done  sleep 0.1 &", self.run_line(""))

    def test_background_job_reports_failure(self):
        self.run_line("sh -c 'exit 4' &")
        time.sleep(0.3)
        self.assertIn("[1]+ Exit 4", self.run_line(""))

    def test_background_reader_is_stopped(self):
        self.run_line("cat &")
        time.sleep(0.3)
        self.assertIn("[1]+ Stopped  cat &", self.run_line(""))
        self.start("fg")
        self.send("hi\n\x04")
        self.assertIn("hi\r\nhi\r\n", self.wait_for(re.escape(PROMPT) + "$"))

    def test_fg_in_a_pipeline_is_refused(self):
        self.run_line("sleep 100 &")
        self.assertIn("no job control", self.run_line("fg | cat"))
        self.assertRegex(self.run_line("jobs"), r"\[1\] \d+ Running")

    def test_job_numbers_do_not_run_out(self):
        for _ in range(100):
            self.assertRegex(self.run_line("true &"), r"\[[1-9]\d*\] \d+")
        time.sleep(0.3)
        self.run_line("")
        self.assertRegex(self.run_line("true &"), r"\[1\] \d+")

    def test_end_of_file_leaves_the_shell(self):
        self.send("\x04")
        self.assertEqual(os.waitstatus_to_exitcode(os.waitpid(self.pid, 0)[1]), 0)


if __name__ == "__main__":
    unittest.main()
