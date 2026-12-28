# Case files

The printable files go here: `thread-hopper-bulb-*.stl` and `thread-hopper-wall-*.stl`. `tools/deploy-web`
publishes every `.stl` in this folder. The CAD source (SolidCraft) is kept outside this repo, in the `hardware` folder beside it.

When the files have passed a test print, add them and replace the "STL coming soon" label in `../cases.html`
with download links, such as `<a class="button" href="case/thread-hopper-wall-shell.stl" download>`. Then update
the "coming after a test print" text in `../index.html` (the two-drawing feature near the top) and the "haven't printed one yet" text in `../cases.html`.
