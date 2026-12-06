---
name: "BluePrint Docs — Studio Botanical"
description: "A crisp, architectural documentation design system pairing deep botanical teal and warm ochre on soft sage-ivory surfaces with sharp 2px–4px grid geometry."
---

## Overview

BluePrint's documentation house-style is engineered for technical clarity, high information density, and effortless long-form reading. Inspired by architectural drafting sheets and modern systems manuals, it pairs a calm, low-glare sage-ivory canvas with deep botanical teal for interactive focus and warm ochre for contract highlights and callouts.

The target audience is systems and application engineers learning BluePrint's unified OOP, functional, and design-by-contract model. The interface feels authoritative, structured, and unhurried—never flashy or cluttered.

## Colors

The palette is anchored by a deep botanical teal (`primary`) for navigation state, links, and primary actions, balanced against warm ochre (`secondary`) for callout accents, warnings, and behavioral contract badges. Surfaces step through subtle sage-tinted neutrals (`surface`, `surface-container-low`, `surface-container`) while code blocks sit on a dedicated deep charcoal-slate (`code-surface`) for high-contrast syntax legibility.

- **Primary:** Deep botanical teal (`#005C55` in light mode, `#80D5CB` in dark mode) used for active sidebar items, inline links, and primary buttons.
- **Secondary:** Warm ochre (`#9B4500` in light mode, `#FFB68E` in dark mode) used for note callouts, contract tags, and secondary highlights.
- **Code Surfaces:** Deep slate-teal (`#141A19`) with calibrated syntax tokens (`code-keyword`, `code-type`, `code-string`, `code-comment`) so BluePrint code examples stay scannable without harsh pure-black glare.

```yaml
colors:
  code-surface: "#141A19"
  code-header: "#1B2322"
  on-code-surface: "#E6ECEA"
  code-muted: "#8B9E9A"
  code-keyword: "#5EEAD4"
  code-type: "#FCD34D"
  code-string: "#86EFAC"
  code-comment: "#7B8E8A"
  success: "#15803D"
  on-success: "#FFFFFF"
  light:
    primary: "#005C55"
    on-primary: "#FFFFFF"
    primary-container: "#0F766E"
    on-primary-container: "#A3FAEF"
    secondary: "#9B4500"
    on-secondary: "#FFFFFF"
    secondary-container: "#FFF1E8"
    on-secondary-container: "#682C00"
    tertiary: "#7F4025"
    on-tertiary: "#FFFFFF"
    error: "#BA1A1A"
    on-error: "#FFFFFF"
    error-container: "#FFDAD6"
    on-error-container: "#93000A"
    background: "#F7FAF8"
    on-background: "#181C1C"
    surface: "#F7FAF8"
    surface-container-lowest: "#FFFFFF"
    surface-container-low: "#F1F4F3"
    surface-container: "#EBEFED"
    surface-container-high: "#E5E9E7"
    on-surface: "#181C1C"
    on-surface-variant: "#3E4947"
    outline: "#6E7977"
    outline-variant: "#BDC9C6"
    inverse-surface: "#2D3130"
    inverse-on-surface: "#EEF1F0"
  dark:
    primary: "#80D5CB"
    on-primary: "#003733"
    primary-container: "#0F766E"
    on-primary-container: "#A3FAEF"
    secondary: "#FFB68E"
    on-secondary: "#532200"
    secondary-container: "#3B1A06"
    on-secondary-container: "#FFE2D5"
    tertiary: "#FFB598"
    on-tertiary: "#552007"
    error: "#FFB4AB"
    on-error: "#690005"
    error-container: "#93000A"
    on-error-container: "#FFDAD6"
    background: "#101414"
    on-background: "#E0E3E1"
    surface: "#101414"
    surface-container-lowest: "#0B0F0E"
    surface-container-low: "#181C1C"
    surface-container: "#1C2020"
    surface-container-high: "#262B2A"
    on-surface: "#E0E3E1"
    on-surface-variant: "#BDC9C6"
    outline: "#889391"
    outline-variant: "#3E4947"
    inverse-surface: "#E0E3E1"
    inverse-on-surface: "#2D3130"
```

## Typography

A three-font technical pairing balances modernist structure with dense readability. **Outfit** gives page titles and section headings crisp geometric presence; **Geist** handles long-form prose, tables, and sidebar navigation with high x-height legibility; **Geist Mono** renders inline identifiers, CLI flags, and multi-line BluePrint code examples with clear glyph distinction.

```yaml
typography:
  display-lg:
    fontFamily: "Outfit"
    fontSize: 40px
    fontWeight: 700
    lineHeight: 48px
    letterSpacing: -0.8px
  display-lg-mobile:
    fontFamily: "Outfit"
    fontSize: 30px
    fontWeight: 700
    lineHeight: 36px
    letterSpacing: -0.5px
  headline-lg:
    fontFamily: "Outfit"
    fontSize: 26px
    fontWeight: 600
    lineHeight: 34px
    letterSpacing: -0.4px
  headline-md:
    fontFamily: "Outfit"
    fontSize: 20px
    fontWeight: 600
    lineHeight: 28px
    letterSpacing: -0.2px
  headline-sm:
    fontFamily: "Outfit"
    fontSize: 16px
    fontWeight: 600
    lineHeight: 24px
    letterSpacing: -0.1px
  title-md:
    fontFamily: "Geist"
    fontSize: 15px
    fontWeight: 600
    lineHeight: 22px
    letterSpacing: 0px
  body-lg:
    fontFamily: "Geist"
    fontSize: 17px
    fontWeight: 400
    lineHeight: 27px
    letterSpacing: 0px
  body-md:
    fontFamily: "Geist"
    fontSize: 15px
    fontWeight: 400
    lineHeight: 24px
    letterSpacing: 0px
  body-sm:
    fontFamily: "Geist"
    fontSize: 13px
    fontWeight: 400
    lineHeight: 20px
    letterSpacing: 0px
  label-lg:
    fontFamily: "Geist"
    fontSize: 14px
    fontWeight: 500
    lineHeight: 20px
    letterSpacing: 0px
  label-md:
    fontFamily: "Geist"
    fontSize: 12px
    fontWeight: 500
    lineHeight: 16px
    letterSpacing: 0.2px
  label-sm:
    fontFamily: "Geist"
    fontSize: 11px
    fontWeight: 600
    lineHeight: 16px
    letterSpacing: 0.4px
  code-md:
    fontFamily: "Geist Mono"
    fontSize: 13px
    fontWeight: 400
    lineHeight: 21px
    letterSpacing: 0px
  code-sm:
    fontFamily: "Geist Mono"
    fontSize: 12px
    fontWeight: 400
    lineHeight: 18px
    letterSpacing: 0px
```

## Layout & Spacing

The documentation shell uses a **Three-Column Fixed-Max-Width Grid** (`max-w-[1440px]`) on desktop (`1280px+`):
1. **Sticky Top Bar (`56px`)**: Brand mark, version selector, global search trigger (`⌘K`), and top-level links (`Docs`, `Spec`, `Stdlib`, `GitHub`).
2. **Left Navigation Sidebar (`256px`)**: Sticky full-height rail listing all documentation chapters grouped logically, with active indicator and chapter numbers.
3. **Central Reading Column (`minmax(0, 1fr)`, content bounded to `760px`)**: Generous breathing room around prose, dense 2-column feature/goal grids, callouts, syntax-highlighted code blocks, and reference tables.
4. **Right Table of Contents (`216px`)**: Sticky "On this page" anchor list with active section tracking and quick links.

On mobile (`< 1024px`), the sidebars collapse behind a drawer toggle and the main column reflows to a single fluid column with `16px` horizontal padding. A strict `4px` base grid governs all spacing.

```yaml
spacing:
  xs: 4px
  sm: 8px
  md: 12px
  lg: 16px
  xl: 24px
  2xl: 32px
  3xl: 48px
```

## Elevation & Depth

This system uses **Sharp Grid** flat architecture with zero drop shadows. Hierarchy is communicated through:
- **Crisp 1px Hairline Dividers**: `outline-variant` (`#BDC9C6`) separates the top bar, left sidebar, right TOC, and table rows.
- **Subtle Tonal Stepping**: Cards, callouts, and inline badges step cleanly from `surface` (`#F7FAF8`) to `surface-container-lowest` (`#FFFFFF`) or `surface-container-low` (`#F1F4F3`).
- **No Drop Shadows or Blur**: Surfaces stay grounded and sharp, keeping dense technical pages fast to scan.

## Shapes

Architectural, sharp-grid geometry with tight corner radii (`2px`–`6px`) reinforces the precision of a systems language.

```yaml
rounded:
  sm: 2px
  DEFAULT: 4px
  md: 6px
  lg: 8px
  full: 9999px
```

## Motion & Micro-interaction

Motion is crisp and functional. Hover and focus transitions on navigation links, copy-code buttons, and search triggers complete in `120ms`. Nothing loops, bounces, or animates layout properties.

```yaml
motion:
  state-change:
    duration: 120ms
    delay: 0ms
    timingFunction: ease-out
  surface-enter:
    duration: 200ms
    delay: 0ms
    timingFunction: cubic-bezier(0.2, 0, 0, 1)
```

## Voice & Content Strategy

- **Tone:** Direct, technical, and precise. Explain *why* a construct exists alongside *how* it works. Avoid marketing fluff ("revolutionary", "seamless").
- **Capitalisation:** Sentence case for section headings, navigation items, and button labels; Title Case only for proper language constructs (`BluePrint`, `Operation Blueprints`).
- **Terminology:** Always write `BluePrint` for the language and `blueprint` (lowercase) for the language construct. Use `requires`, `ensures`, and `default` in monospace inline code.
- **Code & Contracts:** Every code example is runnable-looking, properly indented (4 spaces), and paired with a clear language/file label and copy action.

## Components

Component implementations live as individual HTML sticker sheet files in
`components/`. Each file contains the canonical, styled HTML components with
`<!-- COMPONENT: name -->` comment markers. Read each file before use.

- **Alert** → `@components/alert.html` — `alert-info`
- **Badge** → `@components/badge.html` — `badge-numeric`, `badge-dot`
- **Button** → `@components/button.html` — `button-primary`, `button-icon`, `button-with-icon`
- **Card** → `@components/card.html` — `card-elevated`, `card-action`, `card-interactive`, `card-interactive-2`
- **Typography** → `@components/typography.html` — `typography-display`, `typography-body`, `typography-label`
