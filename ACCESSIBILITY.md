# Accessibility

DeGhoster is a Windows program with a tray icon, a tray menu and three small windows: status, settings and
info. All of them work with the keyboard alone.

## Using it

- **Tray icon:** Windows+B and the arrow keys reach it. Enter or Space opens the status window, the menu key
  or Shift+F10 opens the menu.
- **Status window:** Tab moves between the list and the buttons, the arrow keys select a line, Space or Enter
  switches the eye of the selected line or presses the button, Esc closes. The focused button has a frame.
- **Tray menu:** a Windows menu with the main switch, one entry per detected window, settings, info and exit.
  The state of the switches is passed on to assistive technology, and the menu uses the system colors in
  high contrast mode.
- **Settings and info window:** Tab moves between the controls, Space switches, the arrow keys, Page Up, Page
  Down, Home and End move the slider, Esc closes. The focused control has a focus rectangle.
- **Screen reader:** the buttons have names, the power button and the lines of the list say "Active" or
  "Inactive", and the switch and the slider in the settings tell their kind, state and value. Changes are
  spoken.
- **Display:** follows the light or dark theme and the scaling of each monitor. Right-to-left languages are
  mirrored.
- **Language:** 27 languages.
- **Installer:** can run without any dialog, see [docs/Install.md](docs/Install.md).
- **Remote cursor:** DeGhoster can enlarge the small cursor in AnyDesk and Remote Desktop sessions, see the
  [user manual](docs/UserManual.md#enlarging-the-anydesk-cursor).

## Known limitations

- **Info window with a screen reader:** the description is spoken when the window opens; the tagline, the
  copyright and the license line are only painted and cannot be read. The [README](README.md) has the
  tagline and the license.
- **High contrast mode:** only the tray menu uses its colors; the windows keep the light or dark theme.
- **Power button in the status window:** it shows its state only by color. The tray menu shows it as text, and a
  screen reader reads it.
- **Diagrams:** the documentation contains Mermaid diagrams, which screen readers may not read in a useful
  way. If the text around a diagram does not say the same, please report it.
- **Language:** the documentation is in English only.

## Reporting a barrier

If something in DeGhoster or its documentation is hard or impossible for you to use, please open a
[bug report](https://github.com/motwok/DeGhoster/issues/new?template=bug_report.yml). You do not need to
tell anything about a disability. Helpful, as far as you can:

- what you wanted to do and what happened instead
- the version of DeGhoster and your operating system
- the assistive technology you use, if any, and its version

Screenshots and recordings are optional. If a required field of the form does not fit, write "n/a".

Reports get the
[`accessibility`](https://github.com/motwok/DeGhoster/issues?q=is%3Aissue+label%3Aaccessibility) label. If
there is a workaround, it is posted in the issue. This is a single-maintainer project, so there is no
promised time for a fix.

## Tested environments

Keyboard-only use of the three windows, the tray icon and the tray menu is tested on Windows 11. The
same was done with the screen reader NVDA 2026.3.3 in English; what it said was checked in its log, not by
someone who uses a screen reader every day. No test with Narrator, JAWS or a braille display has been done so
far, and no conformance with a standard such as WCAG is claimed. Reports about what works and what does not are welcome.

## Contributing

Pull requests are not accepted in this project, see [CONTRIBUTING.md](CONTRIBUTING.md). Reports and
suggestions as an issue help just as much.

## Maintenance

The maintainer ([@motwok](https://github.com/motwok)) keeps this page up to date. If something here is
wrong or missing, please open an issue.
