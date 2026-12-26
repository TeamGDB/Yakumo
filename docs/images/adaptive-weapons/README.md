# Adaptive weapon icons

This pack contains twenty-seven original weapon and action glyphs. The
[common icon pack](../adaptive-controls/README.md) supplies Long Sword and
shared controls, including guard and scope. Hunting Horn uses the recital
glyph, Switch Axe uses morph, and both Bowguns share the ammunition glyph.
Bow keeps its separate coating and shot icons.

Each glyph uses a transparent 64x64 view box, ivory `currentColor` and the shared
button style. `manifest.json` lists the runtime sources.

The offline tool `profiles/mhp3rd/tools/touch_icons.py` converts both manifests
to bounded ImGui geometry. Run it after source edits, then use `--check` to
verify generated output. The runtime does not load SVG files.

Independent vector drawings under the repository MIT license (included).
No original game artwork, screenshots, models or extracted assets are included.
Glyphs have no embedded images, scripts or external resources. See
[source provenance](../../SOURCE_PROVENANCE.md#adaptive-touch-controls) and
[Adaptive controls](../../ADAPTIVE_CONTROLS.md) for behavior and validation limits.
