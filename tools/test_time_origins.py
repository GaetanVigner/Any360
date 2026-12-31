#!/usr/bin/env python3
"""No wait or timeout of any360::sys reads the time base.

The time base (any360/sys/time_base.h) counts from the layer's start; an NT absolute timeout is a system time. The
functions that read the former may be only the clocks a title asks for; every wait takes the host's steady clock for a
length and SystemTime for an absolute time.

    python -I tools/test_time_origins.py
"""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CLOCK = re.compile(r'\b(TimeBase|InterruptTime|UptimeMilliseconds|TickCount|QueryGuest\w+)\(')
# Each file and the lines' functions that may read the time base's origin.
READERS = {
    'layer/sys/include/any360/sys/time_base.h': {'TimeBase'},
    'layer/sys/include/any360/sys/variables.h': {'InterruptTime', 'UptimeMilliseconds'},
    'layer/sys/include/any360/sys/win32.h': {'TickCount'},
    'layer/sys/src/time_base.cpp': {'TimeBase'},
    'layer/sys/src/variables.cpp': {'TimeBase', 'InterruptTime', 'UptimeMilliseconds'},
    'layer/sys/src/win32.cpp': {'TickCount', 'UptimeMilliseconds'},
    'layer/sys/src/xam_win32.cpp': {'TimeBase'},  # QueryPerformanceCounter
    'layer/sys/ppc/exports.cpp': {'TickCount', 'InterruptTime'},
}


def readers(text):
    text = re.sub(r'//[^\n]*', '', text)
    return {m.group(1) for m in CLOCK.finditer(text)}


class Origins(unittest.TestCase):
    def test_only_the_clocks_read_the_time_base(self):
        found = {}
        for folder in ('layer/sys/src', 'layer/sys/ppc', 'layer/sys/include'):
            for path in sorted((ROOT / folder).rglob('*')):
                if path.suffix in ('.cpp', '.h', '.inc'):
                    names = readers(path.read_text(encoding='utf-8'))
                    if names:
                        found[path.relative_to(ROOT).as_posix()] = names
        self.assertEqual(found, READERS)

    def test_the_exports_that_read_it_take_no_timeout(self):
        text = re.sub(r'//[^\n]*', '', (ROOT / 'layer/sys/ppc/exports.cpp').read_text(encoding='utf-8'))
        exports = re.findall(r'^ANY360_SYS_EXPORT\((\w+)\)(.*?)(?=^ANY360_SYS_EXPORT|\Z)', text, re.M | re.S)
        self.assertEqual({name for name, body in exports if readers(body.split('\n}\n')[0].split('}\n')[0])},
                         {'GetTickCount', 'KeQueryInterruptTime'})

    def test_a_wait_on_it_is_seen(self):
        self.assertEqual(readers('// TimeBase()\nconst uint64_t due = InterruptTime() + 5;'), {'InterruptTime'})


if __name__ == '__main__':
    unittest.main()
