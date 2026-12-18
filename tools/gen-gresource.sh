#!/bin/sh
data="$1"; out="$2"
{
  echo '<?xml version="1.0" encoding="UTF-8"?>'
  echo '<gresources><gresource prefix="/docs">'
  echo '<file>style.css</file>'
  echo '<file>dialogs.css</file>'
  for f in "$data"/icons/*.svg; do echo "<file compressed=\"true\">icons/$(basename "$f")</file>"; done
  echo '<file compressed="true" alias="filetypes/io.github.milord_x.Docs.svg">brand/io.github.milord_x.Docs.svg</file>'
  for f in "$data"/filetypes/*.svg; do echo "<file compressed=\"true\">filetypes/$(basename "$f")</file>"; done
  for f in "$data"/elements/*; do echo "<file compressed=\"true\">elements/$(basename "$f")</file>"; done
  for f in "$data"/logos/*; do echo "<file compressed=\"true\">logos/$(basename "$f")</file>"; done
  for f in "$data"/i18n/*.tsv; do [ -e "$f" ] && echo "<file compressed=\"true\">i18n/$(basename "$f")</file>"; done
  for f in "$data"/i18n/lang/*.tsv; do [ -e "$f" ] && echo "<file compressed=\"true\">i18n/lang/$(basename "$f")</file>"; done
  for f in "$data"/guide/*.md; do echo "<file compressed=\"true\">guide/$(basename "$f")</file>"; done
  echo '<file compressed="true">map/world.txt</file>'
  echo '<file compressed="true">pixel.font</file>'
  for f in "$data"/templates/blank*; do echo "<file>templates/$(basename "$f")</file>"; done
  echo '</gresource></gresources>'
} > "$out.tmp"
cmp -s "$out.tmp" "$out" 2>/dev/null && rm "$out.tmp" || mv "$out.tmp" "$out"
