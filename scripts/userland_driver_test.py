"""Replay the foreground handover trace through the real console reader."""

from types import SimpleNamespace
import unittest

from userland_driver import Failure, Machine, read_foreground_pair


class HandoverTest(unittest.TestCase):
    def replay(self, trace):
        machine = Machine.__new__(Machine)
        machine.unread = trace
        # EOF after the supplied trace makes missing output fail immediately.
        with open("/dev/null", "rb") as stream:
            machine.process = SimpleNamespace(stdout=stream)
            read_foreground_pair(machine, {"[60] done\n", "[61] done\n"})
        return machine.unread

    def test_both_lines_and_following_prompt(self):
        for trace in (b"line\r\nline\r\n",
                      b"line\r\n[60] done\r\nline\r\n",
                      b"[61] done\r\nline\r\n[60] done\r\nline\r\n"):
            with self.subTest(trace=trace):
                self.assertEqual(self.replay(trace + b"> "), b"> ")

    def test_missing_line_or_unexpected_output_fails(self):
        for trace in (b"line\r\n[60] done\r\n",
                      b"line\r\n[60] done\r\n[60] done\r\nline\r\n",
                      b"line\r\n[99] done\r\nline\r\n",
                      b"line\r\n[60] failed\r\nline\r\n",
                      b"line\r\nextra\r\nline\r\n",
                      b"badline\r\nline\r\n"):
            with self.subTest(trace=trace), self.assertRaises(Failure):
                self.replay(trace)


if __name__ == "__main__":
    unittest.main()
