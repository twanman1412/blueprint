const fs = require('fs');
const path = require('path');
const { marked } = require('marked');
const hljs = require('highlight.js');

// ---------------------------------------------------------------------------
// Syntax highlighting: BluePrint is highlighted as Java plus its own keywords
// and types. Supports both .bp (implementation) and .bpf (blueprint-only) code.
// ---------------------------------------------------------------------------
const blueprintTypes = [
  'i8', 'i16', 'i32', 'i64', 'i128',
  'u8', 'u16', 'u32', 'u64', 'u128',
  'f32', 'f64', 'fr32', 'fr64',
  'bool', 'str', 'char', 'void', 'var', 'self'
];
const blueprintKeywords = [
  'blueprint', 'implement', 'implements', 'primitive', 'when', 'pure', 'final'
];

hljs.registerLanguage('blueprint', function (h) {
  const java = h.getLanguage('java').rawDefinition(h);
  const keywords = java.keywords;
  keywords.keyword = [...new Set([...keywords.keyword, ...blueprintKeywords])]
    .filter(k => !blueprintTypes.includes(k));
  keywords.type = [...new Set([...keywords.type, ...blueprintTypes])];
  return { ...java, name: 'BluePrint', aliases: ['bp', 'bpf'] };
});

const languageLabels = {
  blueprint: 'BluePrint',
  bash: 'Shell',
  manifest: 'Manifest',
  '': 'Text'
};

function highlight(code, lang) {
  const language = lang && hljs.getLanguage(lang) ? lang : 'plaintext';
  return hljs.highlight(code, { language, ignoreIllegals: true }).value;
}

function escapeHtml(text) {
  return text
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;');
}

function decodeEntities(text) {
  return text
    .replace(/&lt;/g, '<')
    .replace(/&gt;/g, '>')
    .replace(/&quot;/g, '"')
    .replace(/&#39;/g, "'")
    .replace(/&amp;/g, '&');
}

function stripTags(html) {
  return decodeEntities(html.replace(/<[^>]*>/g, ''));
}

// GitHub-style heading slugs, so links such as `types.md#arrays` resolve.
function githubSlug(text) {
  return text
    .toLowerCase()
    .trim()
    .replace(/[^\p{L}\p{N}\s_-]/gu, '')
    .replace(/\s/g, '-');
}

const icons = {
  copy: '<svg class="icon" viewBox="0 0 24 24" aria-hidden="true"><rect x="9" y="9" width="12" height="12" rx="2"/><path d="M5 15V5a2 2 0 0 1 2-2h8"/></svg>',
  info: '<svg class="icon callout-icon" viewBox="0 0 24 24" aria-hidden="true"><circle cx="12" cy="12" r="9"/><path d="M12 11v5"/><path d="M12 7.5h.01"/></svg>',
  search: '<svg class="icon" viewBox="0 0 24 24" aria-hidden="true"><circle cx="11" cy="11" r="7"/><path d="M20 20l-3.5-3.5"/></svg>',
  menu: '<svg class="icon" viewBox="0 0 24 24" aria-hidden="true"><path d="M4 7h16"/><path d="M4 12h16"/><path d="M4 17h16"/></svg>',
  auto: '<svg class="icon icon-auto" viewBox="0 0 24 24" aria-hidden="true"><circle cx="12" cy="12" r="8"/><path d="M12 4a8 8 0 0 1 0 16z" fill="currentColor"/></svg>',
  light: '<svg class="icon icon-light" viewBox="0 0 24 24" aria-hidden="true"><circle cx="12" cy="12" r="4"/><path d="M12 2v2M12 20v2M4.9 4.9l1.4 1.4M17.7 17.7l1.4 1.4M2 12h2M20 12h2M4.9 19.1l1.4-1.4M17.7 6.3l1.4-1.4"/></svg>',
  dark: '<svg class="icon icon-dark" viewBox="0 0 24 24" aria-hidden="true"><path d="M20 14.5A8 8 0 0 1 9.5 4 8 8 0 1 0 20 14.5z"/></svg>',
  arrowUp: '<svg class="icon" viewBox="0 0 24 24" aria-hidden="true"><path d="M12 19V5"/><path d="M6 11l6-6 6 6"/></svg>',
  github: '<svg class="icon" viewBox="0 0 24 24" aria-hidden="true"><path d="M9 19c-4.3 1.4-4.3-2.5-6-3m12 5v-3.5c0-1 .1-1.4-.5-2 2.8-.3 5.5-1.4 5.5-6a4.6 4.6 0 0 0-1.3-3.2 4.2 4.2 0 0 0-.1-3.2s-1.1-.3-3.5 1.3a12.3 12.3 0 0 0-6.2 0C6.5 2.8 5.4 3.1 5.4 3.1a4.2 4.2 0 0 0-.1 3.2A4.6 4.6 0 0 0 4 9.5c0 4.6 2.7 5.7 5.5 6-.6.6-.6 1.2-.5 2V21"/></svg>'
};

// ---------------------------------------------------------------------------
// Documentation structure
// ---------------------------------------------------------------------------
const docStructure = [
  { file: 'index.md', title: 'Introduction', group: 'Getting started' },
  { file: 'syntax.md', title: 'Syntax', group: 'Getting started' },
  { file: 'types.md', title: 'Type system', group: 'Core language' },
  { file: 'control-flow.md', title: 'Control flow', group: 'Core language' },
  { file: 'functions.md', title: 'Functions', group: 'Core language' },
  { file: 'blueprints.md', title: 'Blueprint specifications', group: 'Core language' },
  { file: 'operators.md', title: 'Operations', group: 'Core language' },
  { file: 'memory.md', title: 'Memory management', group: 'Runtime' },
  { file: 'concurrency.md', title: 'Concurrency', group: 'Runtime' },
  { file: 'exceptions.md', title: 'Exception handling', group: 'Runtime' },
  { file: 'modules.md', title: 'Modules', group: 'Libraries' },
  { file: 'stdlib.md', title: 'Standard library', group: 'Libraries' },
  { file: 'examples.md', title: 'Examples', group: 'Libraries' }
];

const repositoryUrl = 'https://github.com/twanman1412/blueprint';

// ---------------------------------------------------------------------------
// Markdown rendering
// ---------------------------------------------------------------------------
function renderChapter(markdown, slug) {
  const headings = [];
  const seen = new Map();
  const renderer = new marked.Renderer();

  renderer.heading = function (html, level) {
    const text = stripTags(html);
    if (level === 1) {
      return `<h1>${html}</h1>\n`;
    }
    const base = githubSlug(text);
    const count = seen.get(base) || 0;
    seen.set(base, count + 1);
    const id = count === 0 ? base : `${base}-${count}`;
    if (level <= 4) {
      headings.push({ level, id, text, html });
    }
    return `<h${level} id="${slug}--${id}">${html}` +
      `<a class="heading-anchor" href="#${slug}/${id}" aria-label="Link to this section">#</a></h${level}>\n`;
  };

  renderer.code = function (code, infostring) {
    const lang = (infostring || '').trim().split(/\s+/)[0];
    const label = languageLabels[lang] || lang;
    return `<div class="code-block">
<div class="code-header"><span class="code-lang">${escapeHtml(label)}</span>` +
      `<button type="button" class="copy-button" aria-label="Copy code">${icons.copy}<span>Copy</span></button></div>
<pre><code class="hljs language-${escapeHtml(lang || 'text')}">${highlight(code, lang)}</code></pre>
</div>\n`;
  };

  renderer.blockquote = function (quote) {
    return `<aside class="callout">${icons.info}<div class="callout-body">${quote}</div></aside>\n`;
  };

  renderer.table = function (header, rows) {
    return `<div class="table-wrap"><table>\n<thead>\n${header}</thead>\n` +
      `${rows ? `<tbody>${rows}</tbody>` : ''}</table></div>\n`;
  };

  // Links between pages (`types.md#arrays`) and within a page (`#arrays`)
  // become routes of the single-page site.
  const defaultLink = marked.Renderer.prototype.link;
  renderer.link = function (href, title, text) {
    let target = href;
    const page = href && href.match(/^([\w-]+)\.md(?:#(.*))?$/);
    if (page) {
      const targetSlug = page[1];
      target = page[2] ? `#${targetSlug}/${page[2]}` : `#${targetSlug}`;
    } else if (href && href.startsWith('#')) {
      target = `#${slug}/${href.slice(1)}`;
    }
    const html = defaultLink.call(this, target, title, text);
    return /^https?:/.test(target) ? html.replace('<a ', '<a target="_blank" rel="noopener" ') : html;
  };

  const html = marked.parse(markdown, { renderer, gfm: true, breaks: false });
  return { html, headings };
}

// ---------------------------------------------------------------------------
// Build
// ---------------------------------------------------------------------------
const buildDir = path.join(__dirname, 'build');
// Where the site is published (GitHub Pages, see .github/workflows/docs.yml).
const siteDomain = 'blueprint.twankuipers.nl';
// Start from an empty output directory so removed files do not linger.
fs.rmSync(buildDir, { recursive: true, force: true });
fs.mkdirSync(buildDir, { recursive: true });

// GitHub Pages reads the custom domain from a CNAME file at the site root.
fs.writeFileSync(path.join(buildDir, 'CNAME'), `${siteDomain}\n`);

for (const asset of ['styles.css', 'app.js']) {
  fs.copyFileSync(path.join(__dirname, 'src', asset), path.join(buildDir, asset));
}

// Logo: logo.svg (light) and logo-dark.svg (dark). At small sizes (top bar,
// favicon) the view box is cropped to the centre of the logo's drawing grid,
// so the mark stays legible.
const cropLogo = svg => svg.replace(/<svg[^>]*>/, tag => tag
  .replace(/viewBox="[^"]*"/, 'viewBox="256 256 512 512"')
  .replace(/\s(width|height)="[^"]*"/g, ''));

fs.mkdirSync(path.join(buildDir, 'img'), { recursive: true });
for (const [source, mark] of [['logo.svg', 'logo-mark.svg'], ['logo-dark.svg', 'logo-mark-dark.svg']]) {
  const svg = fs.readFileSync(path.join(__dirname, source), 'utf8');
  fs.writeFileSync(path.join(buildDir, 'img', source), svg);
  fs.writeFileSync(path.join(buildDir, 'img', mark), cropLogo(svg));
}

// Favicon: the light logo plus a style block that switches it to the dark
// palette (the colours of logo-dark.svg) when the browser is in dark mode.
const logoDarkPalette = {
  '#F0F6F2': '#101414', // background -> surface
  '#DCE2DE': '#262B2A', // grid -> surface-container-high
  '#07524E': '#80D5CB', // mark -> primary
  '#A2500A': '#FFB68E'  // accent -> secondary
};
const darkRules = Object.entries(logoDarkPalette).map(([light, dark]) =>
  `[fill="${light}"]{fill:${dark}}[stroke="${light}"]{stroke:${dark}}`).join('');
const faviconSvg = cropLogo(fs.readFileSync(path.join(__dirname, 'logo.svg'), 'utf8'))
  .replace(/(<svg[^>]*>)/, `$1\n<style>@media (prefers-color-scheme: dark){${darkRules}}</style>`);
fs.writeFileSync(path.join(buildDir, 'favicon.svg'), faviconSvg);

const chapters = [];
docStructure.forEach(doc => {
  const filePath = path.join(__dirname, 'docs', doc.file);
  if (!fs.existsSync(filePath)) {
    console.warn(`Warning: ${doc.file} not found, skipping...`);
    return;
  }
  const slug = path.basename(doc.file, '.md');
  const { html, headings } = renderChapter(fs.readFileSync(filePath, 'utf8'), slug);
  chapters.push({
    slug,
    number: chapters.length + 1,
    navTitle: doc.title,
    title: doc.title,
    group: doc.group,
    html,
    headings
  });
});

// Warn about internal links that do not lead anywhere.
const allIds = new Set();
chapters.forEach(c => c.headings.forEach(h => allIds.add(`${c.slug}/${h.id}`)));
chapters.forEach(c => {
  for (const [, target] of c.html.matchAll(/href="#([\w-]+\/[^"]+)"/g)) {
    if (!allIds.has(target)) {
      console.warn(`Warning: broken link in ${c.slug}.md to #${target}`);
    }
  }
});

const pad = n => String(n).padStart(2, '0');

function sidebarHtml() {
  const groups = [];
  chapters.forEach(c => {
    let group = groups.find(g => g.name === c.group);
    if (!group) {
      group = { name: c.group, chapters: [] };
      groups.push(group);
    }
    group.chapters.push(c);
  });
  return groups.map(group => `
            <div class="nav-group">
                <h2 class="nav-group-title">${group.name}</h2>
                <ul class="nav-list">
${group.chapters.map(c => `                    <li><a class="nav-link" href="#${c.slug}" data-chapter="${c.slug}"><span class="nav-number">${pad(c.number)}</span><span>${c.navTitle}</span></a></li>`).join('\n')}
                </ul>
            </div>`).join('');
}

function chaptersHtml() {
  return chapters.map(c => `
                <article class="chapter" id="chapter-${c.slug}" data-chapter="${c.slug}">
                    <p class="chapter-eyebrow"><span>Chapter ${pad(c.number)}</span><span class="sep">/</span><span class="group">${c.group}</span></p>
                    <div class="prose">
${c.html}
                    </div>
                </article>`).join('');
}

// Data for the client script; `<` is escaped so the JSON cannot close the script tag.
const clientData = JSON.stringify({
  chapters: chapters.map(({ slug, number, navTitle, title, group, headings }) =>
    ({ slug, number, navTitle, title, group, headings }))
}).replace(/</g, '\\u003c');

const stdlib = chapters.find(c => c.slug === 'stdlib');

const htmlPage = `<!DOCTYPE html>
<html lang="en" data-theme-pref="auto">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>BluePrint documentation</title>
    <meta name="description" content="Documentation for the BluePrint programming language.">
    <link rel="canonical" href="https://${siteDomain}/">
    <meta name="theme-color" content="#F7FAF8" media="(prefers-color-scheme: light)">
    <meta name="theme-color" content="#101414" media="(prefers-color-scheme: dark)">
    <link rel="icon" type="image/svg+xml" sizes="any" href="favicon.svg">
    <link rel="preconnect" href="https://fonts.googleapis.com">
    <link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>
    <link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=Geist:wght@400;500;600&family=Geist+Mono:wght@400;500&family=Outfit:wght@600;700&display=swap">
    <link rel="stylesheet" href="styles.css">
    <script>
        (function () {
            var theme = null;
            try { theme = localStorage.getItem('theme'); } catch (e) {}
            if (theme === 'light' || theme === 'dark') {
                document.documentElement.dataset.theme = theme;
                document.documentElement.dataset.themePref = theme;
            }
        })();
    </script>
</head>
<body>
    <a class="skip-link" href="#main">Skip to content</a>

    <header class="topbar">
        <div class="topbar-inner">
            <button type="button" class="button-icon menu-toggle" id="menu-toggle" aria-label="Open navigation" aria-controls="sidebar" aria-expanded="false">${icons.menu}</button>
            <a class="brand" href="#${chapters[0].slug}">
                <img class="logo-light" src="img/logo-mark.svg" alt="" width="28" height="28">
                <img class="logo-dark" src="img/logo-mark-dark.svg" alt="" width="28" height="28">
                <span>BluePrint</span>
                <span class="brand-sub">Docs</span>
            </a>
            <nav class="topnav" aria-label="Primary">
                <a href="#${chapters[0].slug}" data-nav="docs">Docs</a>
${stdlib ? `                <a href="#${stdlib.slug}" data-nav="stdlib">Stdlib</a>\n` : ''}                <a href="${repositoryUrl}" target="_blank" rel="noopener">GitHub</a>
            </nav>
            <div class="topbar-actions">
                <button type="button" class="search-trigger" id="search-trigger" aria-label="Search documentation">
                    ${icons.search}
                    <span class="search-trigger-label">Search docs</span>
                    <kbd><span class="shortcut-mod">⌘</span>K</kbd>
                </button>
                <button type="button" class="button-icon theme-toggle" id="theme-toggle" aria-label="Theme: system">${icons.auto}${icons.light}${icons.dark}</button>
            </div>
        </div>
    </header>

    <div class="shell">
        <nav class="sidebar" id="sidebar" aria-label="Chapters">${sidebarHtml()}
        </nav>
        <div class="scrim" id="scrim"></div>

        <main class="main" id="main" tabindex="-1">
            <div class="reading">${chaptersHtml()}

                <nav class="pager" id="pager" aria-label="Previous and next chapter"></nav>
            </div>
            <footer class="footer">
                <p>BluePrint Programming Language Documentation</p>
            </footer>
        </main>

        <aside class="toc" id="toc" aria-labelledby="toc-title">
            <h2 class="toc-title" id="toc-title">On this page</h2>
            <ul class="toc-list" id="toc-list"></ul>
            <div class="toc-links">
                <button type="button" id="back-to-top">${icons.arrowUp}Back to top</button>
            </div>
        </aside>
    </div>

    <div class="search-backdrop" id="search-backdrop">
        <div class="search-dialog" role="dialog" aria-modal="true" aria-label="Search documentation">
            <div class="search-field">
                ${icons.search}
                <input type="text" id="search-input" placeholder="Search chapters and sections" autocomplete="off" spellcheck="false"
                    role="combobox" aria-expanded="true" aria-controls="search-results" aria-autocomplete="list">
                <kbd>Esc</kbd>
            </div>
            <ul class="search-results" id="search-results" role="listbox" aria-label="Results"></ul>
            <div class="search-footer">
                <span><kbd>↑</kbd><kbd>↓</kbd> to move</span>
                <span><kbd>↵</kbd> to open</span>
            </div>
        </div>
    </div>

    <script>window.BLUEPRINT_DOCS = ${clientData};</script>
    <script src="app.js"></script>
</body>
</html>
`;

fs.writeFileSync(path.join(buildDir, 'index.html'), htmlPage);

console.log('Documentation built successfully!');
console.log('Open build/index.html in your browser to view the documentation.');
console.log('Or run "npm run serve" to start a local server at http://localhost:3000');
