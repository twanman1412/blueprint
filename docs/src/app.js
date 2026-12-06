// BluePrint documentation: client-side navigation, table of contents, search and theme.
(function () {
    'use strict';

    const chapters = window.BLUEPRINT_DOCS.chapters;
    const root = document.documentElement;
    const body = document.body;

    const chapterEls = new Map();
    document.querySelectorAll('.chapter').forEach(el => chapterEls.set(el.dataset.chapter, el));

    let current = null;      // current chapter object
    let headingEls = [];     // headings shown in the right TOC, in document order
    let tocLinks = new Map();

    // ---------- Routing ----------
    function parseHash() {
        const raw = decodeURIComponent(location.hash.replace(/^#\/?/, ''));
        const slash = raw.indexOf('/');
        const slug = slash === -1 ? raw : raw.slice(0, slash);
        const heading = slash === -1 ? null : raw.slice(slash + 1);
        const chapter = chapters.find(c => c.slug === slug) || chapters[0];
        return { chapter, heading: chapter.slug === slug ? heading : null };
    }

    function route() {
        const { chapter, heading } = parseHash();
        const changed = chapter !== current;
        if (changed) showChapter(chapter);

        const target = heading ? document.getElementById(`${chapter.slug}--${heading}`) : null;
        if (target) {
            target.scrollIntoView({ block: 'start' });
        } else if (changed) {
            window.scrollTo(0, 0);
        }
        closeDrawer();
        updateActiveHeading();
    }

    function showChapter(chapter) {
        if (current) chapterEls.get(current.slug).classList.remove('active');
        current = chapter;
        chapterEls.get(chapter.slug).classList.add('active');

        document.querySelectorAll('.nav-link').forEach(link => {
            if (link.dataset.chapter === chapter.slug) link.setAttribute('aria-current', 'page');
            else link.removeAttribute('aria-current');
        });

        const activeNav = chapter.slug === 'stdlib' ? 'stdlib' : 'docs';
        document.querySelectorAll('.topnav [data-nav]').forEach(link => {
            if (link.dataset.nav === activeNav) link.setAttribute('aria-current', 'page');
            else link.removeAttribute('aria-current');
        });

        document.title = `${chapter.title} · BluePrint documentation`;
        renderToc(chapter);
        renderPager(chapter);
    }

    function renderToc(chapter) {
        const list = document.getElementById('toc-list');
        const items = chapter.headings.filter(h => h.level <= 3);
        list.innerHTML = items.map(h => `
            <li class="level-${h.level}">
                <a href="#${chapter.slug}/${h.id}" data-heading="${chapter.slug}--${h.id}">${h.html}</a>
            </li>`).join('');
        document.getElementById('toc').hidden = items.length === 0;

        tocLinks = new Map();
        list.querySelectorAll('a').forEach(a => tocLinks.set(a.dataset.heading, a));
        headingEls = items
            .map(h => document.getElementById(`${chapter.slug}--${h.id}`))
            .filter(Boolean);
    }

    const arrowLeft = '<svg class="icon" viewBox="0 0 24 24" aria-hidden="true"><path d="M15 18l-6-6 6-6"/></svg>';
    const arrowRight = '<svg class="icon" viewBox="0 0 24 24" aria-hidden="true"><path d="M9 18l6-6-6-6"/></svg>';

    function renderPager(chapter) {
        const index = chapters.indexOf(chapter);
        const prev = chapters[index - 1];
        const next = chapters[index + 1];
        const pager = document.getElementById('pager');
        pager.innerHTML = `
            ${prev ? `<a class="pager-link prev" href="#${prev.slug}">
                <span class="pager-label">${arrowLeft}Previous</span>
                <span class="pager-title">${prev.navTitle}</span>
            </a>` : ''}
            ${next ? `<a class="pager-link next" href="#${next.slug}">
                <span class="pager-label">Next${arrowRight}</span>
                <span class="pager-title">${next.navTitle}</span>
            </a>` : ''}`;
    }

    // ---------- Scroll spy ----------
    let spyQueued = false;
    function updateActiveHeading() {
        spyQueued = false;
        const offset = parseInt(getComputedStyle(root).getPropertyValue('--topbar-height'), 10) + 32;
        let active = null;
        for (const el of headingEls) {
            if (el.getBoundingClientRect().top - offset <= 0) active = el;
            else break;
        }
        // At the bottom of the page, the last heading is the one being read
        if (headingEls.length && window.innerHeight + window.scrollY >= document.documentElement.scrollHeight - 2) {
            active = headingEls[headingEls.length - 1];
        }
        tocLinks.forEach((link, id) => link.classList.toggle('active', active !== null && id === active.id));
    }

    window.addEventListener('scroll', () => {
        if (!spyQueued) {
            spyQueued = true;
            requestAnimationFrame(updateActiveHeading);
        }
    }, { passive: true });

    // ---------- Drawer (mobile) ----------
    const menuToggle = document.getElementById('menu-toggle');
    function openDrawer() {
        body.classList.add('drawer-open');
        menuToggle.setAttribute('aria-expanded', 'true');
    }
    function closeDrawer() {
        body.classList.remove('drawer-open');
        menuToggle.setAttribute('aria-expanded', 'false');
    }
    menuToggle.addEventListener('click', () => {
        body.classList.contains('drawer-open') ? closeDrawer() : openDrawer();
    });
    document.getElementById('scrim').addEventListener('click', closeDrawer);

    // ---------- Theme ----------
    const themeToggle = document.getElementById('theme-toggle');
    const themeOrder = ['auto', 'light', 'dark'];
    const themeLabels = { auto: 'Theme: system', light: 'Theme: light', dark: 'Theme: dark' };

    function applyTheme(pref) {
        root.dataset.themePref = pref;
        if (pref === 'auto') root.removeAttribute('data-theme');
        else root.dataset.theme = pref;
        themeToggle.setAttribute('aria-label', themeLabels[pref]);
        themeToggle.title = themeLabels[pref];
    }

    themeToggle.addEventListener('click', () => {
        const pref = themeOrder[(themeOrder.indexOf(root.dataset.themePref) + 1) % themeOrder.length];
        if (pref === 'auto') localStorage.removeItem('theme');
        else localStorage.setItem('theme', pref);
        applyTheme(pref);
    });

    applyTheme(root.dataset.themePref || 'auto');

    // ---------- Copy code ----------
    const copyIcon = '<svg class="icon" viewBox="0 0 24 24" aria-hidden="true"><rect x="9" y="9" width="12" height="12" rx="2"/><path d="M5 15V5a2 2 0 0 1 2-2h8"/></svg>';
    const checkIcon = '<svg class="icon" viewBox="0 0 24 24" aria-hidden="true"><path d="M20 6L9 17l-5-5"/></svg>';

    document.addEventListener('click', event => {
        const button = event.target.closest('.copy-button');
        if (!button) return;
        const code = button.closest('.code-block').querySelector('pre code').textContent;
        const done = () => {
            button.classList.add('copied');
            button.innerHTML = `${checkIcon}<span>Copied</span>`;
            clearTimeout(button._reset);
            button._reset = setTimeout(() => {
                button.classList.remove('copied');
                button.innerHTML = `${copyIcon}<span>Copy</span>`;
            }, 1500);
        };
        if (navigator.clipboard && window.isSecureContext) {
            navigator.clipboard.writeText(code).then(done, () => fallbackCopy(code) && done());
        } else if (fallbackCopy(code)) {
            done();
        }
    });

    function fallbackCopy(text) {
        const area = document.createElement('textarea');
        area.value = text;
        area.setAttribute('readonly', '');
        area.style.position = 'fixed';
        area.style.opacity = '0';
        document.body.appendChild(area);
        area.select();
        let ok = false;
        try { ok = document.execCommand('copy'); } catch (e) { ok = false; }
        area.remove();
        return ok;
    }

    document.getElementById('back-to-top').addEventListener('click', () => window.scrollTo(0, 0));

    // ---------- Search ----------
    const searchIndex = [];
    chapters.forEach(chapter => {
        searchIndex.push({ chapter, heading: null, text: chapter.navTitle, html: chapter.navTitle, level: 1 });
        chapter.headings.forEach(h => searchIndex.push({ chapter, heading: h, text: h.text, html: h.html, level: h.level }));
    });

    const backdrop = document.getElementById('search-backdrop');
    const input = document.getElementById('search-input');
    const results = document.getElementById('search-results');
    let matches = [];
    let selected = 0;
    let lastFocus = null;

    function openSearch() {
        lastFocus = document.activeElement;
        closeDrawer();
        backdrop.classList.add('open');
        body.classList.add('search-open');
        input.value = '';
        runSearch();
        input.focus();
    }

    function closeSearch() {
        backdrop.classList.remove('open');
        body.classList.remove('search-open');
        if (lastFocus && lastFocus.focus) lastFocus.focus();
    }

    function escapeHtml(s) {
        return s.replace(/[&<>"]/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
    }

    function highlight(text, query) {
        if (!query) return escapeHtml(text);
        const i = text.toLowerCase().indexOf(query);
        if (i === -1) return escapeHtml(text);
        return escapeHtml(text.slice(0, i)) + '<mark>' + escapeHtml(text.slice(i, i + query.length)) + '</mark>' + escapeHtml(text.slice(i + query.length));
    }

    function runSearch() {
        const query = input.value.trim().toLowerCase();
        if (!query) {
            matches = searchIndex.filter(e => e.level === 1);
        } else {
            const terms = query.split(/\s+/);
            matches = searchIndex
                .map(entry => {
                    const text = entry.text.toLowerCase();
                    const haystack = `${text} ${entry.chapter.navTitle.toLowerCase()}`;
                    if (!terms.every(t => haystack.includes(t))) return null;
                    let score = entry.level;
                    if (text.startsWith(query)) score -= 10;
                    else if (text.includes(query)) score -= 5;
                    return { entry, score };
                })
                .filter(Boolean)
                .sort((a, b) => a.score - b.score)
                .slice(0, 40)
                .map(m => m.entry);
        }
        selected = 0;

        if (!matches.length) {
            results.innerHTML = `<li class="search-empty">No results for “${escapeHtml(input.value.trim())}”</li>`;
            return;
        }
        results.innerHTML = matches.map((entry, i) => {
            const path = entry.heading
                ? `${String(entry.chapter.number).padStart(2, '0')} · ${escapeHtml(entry.chapter.navTitle)}`
                : `Chapter ${String(entry.chapter.number).padStart(2, '0')} · ${escapeHtml(entry.chapter.group)}`;
            return `<li class="search-result" role="option" id="search-result-${i}" data-index="${i}" aria-selected="${i === selected}">
                <span class="search-result-title">${highlight(entry.text, query)}</span>
                <span class="search-result-path">${path}</span>
            </li>`;
        }).join('');
        input.setAttribute('aria-activedescendant', 'search-result-0');
    }

    function select(i) {
        if (!matches.length) return;
        selected = (i + matches.length) % matches.length;
        results.querySelectorAll('.search-result').forEach(el => {
            const on = Number(el.dataset.index) === selected;
            el.setAttribute('aria-selected', String(on));
            if (on) el.scrollIntoView({ block: 'nearest' });
        });
        input.setAttribute('aria-activedescendant', `search-result-${selected}`);
    }

    function go(entry) {
        closeSearch();
        const hash = entry.heading ? `#${entry.chapter.slug}/${entry.heading.id}` : `#${entry.chapter.slug}`;
        if (location.hash === hash) route();
        else location.hash = hash;
    }

    input.addEventListener('input', runSearch);
    input.addEventListener('keydown', event => {
        if (event.key === 'ArrowDown') { event.preventDefault(); select(selected + 1); }
        else if (event.key === 'ArrowUp') { event.preventDefault(); select(selected - 1); }
        else if (event.key === 'Enter' && matches[selected]) { event.preventDefault(); go(matches[selected]); }
    });
    results.addEventListener('click', event => {
        const item = event.target.closest('.search-result');
        if (item) go(matches[Number(item.dataset.index)]);
    });
    results.addEventListener('mousemove', event => {
        const item = event.target.closest('.search-result');
        if (item && Number(item.dataset.index) !== selected) select(Number(item.dataset.index));
    });
    backdrop.addEventListener('click', event => {
        if (event.target === backdrop) closeSearch();
    });
    document.getElementById('search-trigger').addEventListener('click', openSearch);

    // ---------- Keyboard ----------
    document.addEventListener('keydown', event => {
        const typing = /^(INPUT|TEXTAREA|SELECT)$/.test(event.target.tagName) || event.target.isContentEditable;
        const searchOpen = backdrop.classList.contains('open');

        if ((event.metaKey || event.ctrlKey) && event.key.toLowerCase() === 'k') {
            event.preventDefault();
            searchOpen ? closeSearch() : openSearch();
            return;
        }
        if (event.key === 'Escape') {
            if (searchOpen) closeSearch();
            else closeDrawer();
            return;
        }
        if (typing || searchOpen || event.metaKey || event.ctrlKey || event.altKey) return;

        if (event.key === '/') {
            event.preventDefault();
            openSearch();
        } else if (event.key === 'ArrowLeft' || event.key === 'ArrowRight') {
            const index = chapters.indexOf(current) + (event.key === 'ArrowLeft' ? -1 : 1);
            if (chapters[index]) location.hash = `#${chapters[index].slug}`;
        }
    });

    // Show the platform's shortcut in the search trigger
    if (!/Mac|iPhone|iPad/.test(navigator.platform)) {
        document.querySelectorAll('.shortcut-mod').forEach(el => { el.textContent = 'Ctrl'; });
    }

    window.addEventListener('hashchange', route);
    route();
})();
