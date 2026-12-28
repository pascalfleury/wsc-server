"""Levels of a universe as the scenarios write them."""

import re

RAMP = bytes(i % 256 for i in range(512))


class Levels:
    """Such as "level 50 in the channels 1 to 100"."""

    PATTERN = (r"level \d+(?: in the channels? \d+(?: to \d+)?)?|"
               r"a ramp of levels")

    def __init__(self, text):
        self.text = text
        if text.startswith("a ramp"):
            self.first, self.values = 1, RAMP
            return
        level, *channels = map(int, re.findall(r"\d+", text))
        self.first, last = (channels * 2)[:2] if channels else (1, 512)
        self.values = bytes([level]) * (last - self.first + 1)

    def __eq__(self, other):
        return self.text == other.text

    def packet(self):
        if self.first != 1:
            raise AssertionError("a sACN packet starts with channel 1")
        return self.values

    def match(self, levels):
        start = self.first - 1
        return levels[start:start + len(self.values)] == self.values
