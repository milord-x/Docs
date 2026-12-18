#!/usr/bin/env python3
import pathlib, sys, datetime
out = pathlib.Path(__file__).resolve().parent.parent / 'data/templates'
from docx import Document
from docx.shared import Mm, Pt, RGBColor
from docx.oxml.ns import qn
d = Document(); s = d.sections[0]
s.page_width, s.page_height = Mm(210), Mm(297)
s.left_margin, s.right_margin, s.top_margin, s.bottom_margin = Mm(25), Mm(20), Mm(20), Mm(20)
def font(st, name, size, bold=None, color=None, before=None, after=None):
    f = st.font; f.name = name; f.size = Pt(size)
    rf = st.element.get_or_add_rPr().get_or_add_rFonts()
    for a in ('asciiTheme', 'hAnsiTheme', 'eastAsiaTheme', 'cstheme'): rf.attrib.pop(qn('w:'+a), None)
    for a in ('ascii', 'hAnsi', 'cs', 'eastAsia'): rf.set(qn('w:'+a), name)
    if bold is not None: f.bold = bold
    if color: f.color.rgb = RGBColor.from_string(color)
    p = st.paragraph_format
    if before is not None: p.space_before = Pt(before)
    if after is not None: p.space_after = Pt(after)
n = d.styles['Normal']; font(n, 'Arial', 11, after=6); n.paragraph_format.line_spacing = 1.15
for i, (sz, c, b, a) in enumerate(((20, '000000', 20, 6), (16, '000000', 18, 6), (14, '434343', 16, 4), (12, '666666', 14, 4)), 1):
    font(d.styles[f'Heading {i}'], 'Arial', sz, False, c, b, a)
font(d.styles['Title'], 'Arial', 26, False, '000000', 0, 3); font(d.styles['Subtitle'], 'Arial', 15, False, '666666', 0, 16)
d.styles['Subtitle'].font.italic = False
pb = d.styles['Title'].element.pPr.find(qn('w:pBdr'))
if pb is not None: d.styles['Title'].element.pPr.remove(pb)
cp = d.core_properties; cp.author = cp.comments = cp.title = ''; d.save(out/'blank.docx')
from openpyxl import Workbook
for name, f in (('Sheet1', 'blank.xlsx'), ('Лист1', 'blank-ru.xlsx')):
    w = Workbook(); w.active.title = name; w.properties.creator = ''; w.save(out/f)
from pptx import Presentation
from pptx.util import Inches
p = Presentation(); ow = p.slide_width; p.slide_width, p.slide_height = Inches(13.333), Inches(7.5)
k = p.slide_width / ow
for holder in [p.slide_master, *p.slide_layouts]:
    for sh in holder.placeholders:
        if sh._element.spPr.find('{http://schemas.openxmlformats.org/drawingml/2006/main}xfrm') is not None:
            l, wd = sh.left, sh.width; sh.left = int(l*k); sh.width = int(wd*k)
p.slides.add_slide(p.slide_layouts[0]); p.core_properties.author = p.core_properties.title = ''; p.save(out/'blank.pptx')
