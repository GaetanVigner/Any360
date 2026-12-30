#!/usr/bin/env python3
"""Tests of tools/d3d_flush_shaders.py: its readings on instructions written here, then on the titles whose generated
code is on this machine.

    python tools/test_d3d_flush_shaders.py
"""
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_draw_helpers  # noqa: E402
import d3d_flush_shaders as flush  # noqa: E402
from d3d_texture_models import folders  # noqa: E402


class Normal(unittest.TestCase):
    def test_addresses(self):
        asm = ['lis r11,-32249', 'addi r7,r1,96', 'addi r4,r11,-20424', 'lis r12,-16442', 'ori r12,r12,53247', 'lis r9,1',
               'li r9,0', 'addi r8,r9,4']
        self.assertEqual(flush.addresses(asm), ({2: 0x8206B038}, {0}))

    def test_offsets(self):
        lines, calls, unnamed, _ = flush.normal(0x82000000, ['mflr r12', 'bl 0x82000900', 'lwz r11,5000(r30)', 'stb r9,6000(r30)',
                                                             'lwz r11,872(r31)', 'li r10,8712', 'bl 0x82000300',
                                                             'beq 0x82000008', 'lwz r10,6000(r3)'], {5000: 'one'})
        self.assertEqual(lines[2:], ['lwz r11,one(r30)', 'stb r9,?0(r30)', 'lwz r11,872(r31)', 'li r10,8712', 'call', 'beq @2',
                                     'lwz r10,?0(r3)'])
        self.assertEqual((calls, unnamed), ([0x82000300], [6000]))


class Titles(unittest.TestCase):
    # function, constant list, handler, fields, tables, as read by hand in the titles' code.
    WANTED = {
        ('crackdown', 'default'): (0x826C6C48, 0x826C6A50, 'FlushShadersOrOriginal', (10428, 12420), (0x8206BC24, 0x820EA160)),
        ('forza2', 'default'): (0x82383A70, 0x82383878, 'FlushShadersOrOriginal', (10428, 12420), (0x82027040, 0x82027050)),
        ('simpsons', 'default'): (0x8245FA00, 0x8245F810, 'FlushShadersWith<13488, 0>', (10556, 12692),
                                  (0x8206B038, 0x8206B048)),
        ('gta4', 'default'): (0x829DAD70, 0x829DAB80, 'FlushShadersWith<13488, 13496>', (10556, 12692),
                              (0x820A0974, 0x820A0988)),
        ('burnoutparadise', 'burnoutupdate'): (0x88698678, 0x88698488, 'FlushShadersWith<13504, 13512>',
                                               (10556, 12700), (0x88001978, 0x88001988))}

    def test_titles(self):
        ran = 0
        for (title, module), (function, constants, handler, fields, tables) in self.WANTED.items():
            if module not in [g.name for g in folders(title)]:
                continue
            ran += 1
            bodies, values = d3d_draw_helpers.title_bodies(title, module), d3d_draw_helpers.values_of(title)
            build, refused = flush.recognise(bodies, values)
            self.assertEqual(refused, [])
            self.assertEqual((build['function'], build['list'], flush.handler(build)), (function, constants, handler))
            self.assertEqual((build['fields']['color_control'], build['fields']['shader_interpolation']), fields)
            self.assertEqual((build['swizzles'], build['sizes']), tables)
            for field, offset in build['fields'].items():
                self.assertEqual(values[field], offset, '%s %s' % (title, field))
                self.assertIsNone(flush.recognise(bodies, dict(values, **{field: offset + 4}))[0])
            for mask, bit in build['masks'].items():
                self.assertEqual(values[mask], bit, '%s %s' % (title, mask))
                self.assertIsNone(flush.recognise(bodies, dict(values, **{mask: bit * 2}))[0])
            self.changed(bodies, values, build)
        if not ran:
            self.skipTest('no generated code of these titles on this machine')

    def changed(self, bodies, values, build):
        """One instruction of the flush or of a function it calls changed: refused."""
        names = {int(n[-8:], 16): n for n in bodies}
        for at in (build['function'], build['list'], build['copy'], build['link']):
            asm = bodies[names[at]]
            for i in range(9, len(asm) - 4, 41):
                other = dict(bodies, **{names[at]: asm[:i] + ['nop'] + asm[i + 1:]})
                self.assertIsNone(flush.recognise(other, values)[0], 'sub_%08X %d' % (at, i))

    def test_other_builds(self):
        for title in ('mirrorsedge', 'sonic06'):
            for generated in folders(title):
                self.assertIsNone(flush.recognise(d3d_draw_helpers.title_bodies(title, generated.name),
                                                  d3d_draw_helpers.values_of(title))[0])


if __name__ == '__main__':
    unittest.main()
