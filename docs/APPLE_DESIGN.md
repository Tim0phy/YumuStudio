# Apple-inspired UI direction

Yumu Studio keeps native Qt Widgets. The redesign applies Apple's design ideas
without embedding a web view or imitating macOS window chrome.

## Structure

- **Sidebar**: Workspace, Models, Settings. One primary path per task.
- **Workspace**: starts with a single welcome/drop action rather than an empty
  player. After media is loaded the primary command is Transcribe; Translate
  and Export only become available when subtitles exist. Import and timeline
  refinement tools live under one **More** menu instead of competing with the
  primary path.
- **Models**: runtime and model library are separate cards; installing a
  runtime is a one-time action, choosing a model is the frequent one. The
  primary install/use action stays above the fold, with quantization and
  measured metadata below it.
- **Settings**: only preferences, no model installation or hidden legacy
  engine lists.
- **Empty states**: both the preview and subtitle list explain the next
  action, so a new user never faces a blank canvas with no wayfinding.

## Visual tokens

- Neutral layered surfaces, one system-blue accent, system UI font with a
  Traditional Chinese fallback.
- 8–10 px radii, 1 px hairline borders, no decorative shadows or gradients.
- Body text 10 pt; headings use size and weight, not colour alone.
- 34–40 px desktop targets. Dense tables remain readable at 1200 px wide.

All colours live in `src/uitheme.*` and are interpolated into `src/theme.qss`.
Do not add per-widget hard-coded colours; custom painters must use UiTheme.

## Motion and feedback

- Pressed state is immediate; no waiting for release.
- Page changes use a short cross-fade that does not capture mouse input.
- Windows' "show animations" setting is respected; when disabled, pages switch
  instantly.
- Timeline dragging remains 1:1 with the pointer and uses the existing magnetic
  snapping and single undo gesture.
- Menus and dialogs remain anchored to their trigger; no full-screen animated
  overlays.

## Accessibility

- Keyboard focus remains visible with a 2 px accent/text edge.
- Glyph-only controls have tooltips and accessible names where needed.
- The app is usable at the 1080×720 minimum size; long content scrolls rather
  than clipping.
- Contrast is checked in both light and dark modes.

## Why Qt Widgets

The existing preview, waveform and subtitle editor are highly custom-painted
and rely on native video overlays. Keeping Widgets preserves those behaviours,
avoids WebEngine, and keeps the binary and interaction model small.
