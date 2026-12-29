R"JS(
((native) => {
    'use strict';
    delete globalThis.__dom;
    const nodes = new Map();
    const listeners = new WeakMap();
    const send = (op, node, a = '', b = '') => native(op, node, String(a), String(b));
    const element = id => {
        if (!id)
            return null;
        if (!nodes.has(id))
            nodes.set(id, new Element(id));
        return nodes.get(id);
    };

    function events(target, id) {
        const types = new Map();
        listeners.set(target, types);
        target.addEventListener = (name, fn, options) => {
            if (typeof fn !== 'function')
                return;
            if (!types.has(name)) {
                const root = id || send('query', 0, 'html') || send('query', 0, 'body');
                if (root)
                    send('listen', root, name);
                types.set(name, new Map());
            }
            if (!types.get(name).has(fn))
                types.get(name).set(fn, Boolean(options && options.once));
        };
        target.removeEventListener = (name, fn) => types.get(name)?.delete(fn);
        for (const name of ['click', 'input', 'change', 'focus', 'blur', 'load', 'message', 'submit']) {
            let handler = null;
            Object.defineProperty(target, 'on' + name, {
                get() { return handler; },
                set(fn) {
                    target.removeEventListener(name, handler);
                    handler = typeof fn === 'function' ? fn : null;
                    target.addEventListener(name, handler);
                }
            });
        }
    }

    function fire(type, target, currentTarget, prevented = false, data) {
        const fns = listeners.get(currentTarget)?.get(type);
        if (!fns)
            return 0;
        let flags = 0;
        const event = {
            type, target, currentTarget, data,
            get defaultPrevented() { return prevented || Boolean(flags & 1); },
            preventDefault() { flags |= 1; },
            stopPropagation() { flags |= 2; },
            stopImmediatePropagation() { flags |= 6; }
        };
        for (const [fn, once] of [...fns]) {
            if (flags & 4)
                break;
            if (!fns.has(fn))
                continue;
            if (once)
                fns.delete(fn);
            try {
                fn.call(currentTarget, event);
            } catch (error) {
                send('log', 0, String(error));
            }
        }
        return flags;
    }

    const propertyName = name => name.replace(/[A-Z]/g, c => '-' + c.toLowerCase());
    function style(id) {
        const api = {
            get cssText() { return send('css', id); },
            set cssText(value) { send('cssText', id, value); },
            getPropertyValue: name => send('style', id, name),
            setProperty: (name, value) => send('setStyle', id, name, value),
            removeProperty: name => send('setStyle', id, name, '')
        };
        return new Proxy(api, {
            get(obj, name) {
                if (name in obj || typeof name !== 'string')
                    return obj[name];
                return api.getPropertyValue(propertyName(name));
            },
            set(obj, name, value) {
                if (name === 'cssText')
                    obj.cssText = value;
                else
                    api.setProperty(propertyName(name), value);
                return true;
            }
        });
    }

    function classes(el) {
        const tokens = () => new Set(el.className.split(/\s+/).filter(Boolean));
        const modify = (add, names) => {
            const list = tokens();
            for (const name of names)
                add ? list.add(name) : list.delete(name);
            el.className = [...list].join(' ');
        };
        return {
            contains: name => tokens().has(name),
            add: (...names) => modify(true, names),
            remove: (...names) => modify(false, names),
            toggle(name, force = !tokens().has(name)) {
                modify(force, [name]);
                return Boolean(force);
            }
        };
    }

    class Element {
        #node;
        constructor(id) {
            this.#node = id;
            events(this, id);
            this.style = style(id);
            this.classList = classes(this);
        }
        get tagName() { return send('tag', this.#node); }
        get id() { return this.getAttribute('id') || ''; }
        set id(value) { this.setAttribute('id', value); }
        get lang() { return this.getAttribute('lang') || ''; }
        set lang(value) { this.setAttribute('lang', value); }
        get parentNode() { return element(send('parent', this.#node)); }
        get parentElement() { return this.parentNode; }
        get firstChild() { return element(send('first', this.#node)); }
        get firstElementChild() { return this.firstChild; }
        get nextSibling() { return element(send('next', this.#node)); }
        get nextElementSibling() { return this.nextSibling; }
        get children() {
            const result = [];
            for (let child = this.firstChild; child; child = child.nextSibling)
                result.push(child);
            return result;
        }
        get childElementCount() { return this.children.length; }
        insertBefore(child, ref) {
            send('insert', this.#node, child.#node, ref == null ? 0 : ref.#node);
            return child;
        }
        appendChild(child) { return this.insertBefore(child, null); }
        prepend(...children) {
            for (const child of children.reverse())
                this.insertBefore(child, this.firstChild);
        }
        append(...children) {
            for (const child of children)
                this.appendChild(child);
        }
        insertAdjacentHTML(position, html) {
            let parent = this, ref = null;
            switch (String(position).toLowerCase()) {
                case 'beforebegin': parent = this.parentNode; ref = this; break;
                case 'afterbegin': ref = this.firstChild; break;
                case 'beforeend': break;
                case 'afterend': parent = this.parentNode; ref = this.nextSibling; break;
                default: throw new SyntaxError('Invalid insertion position');
            }
            send('fragment', parent.#node, ref ? ref.#node : 0, html);
        }
        removeChild(child) {
            send('detach', this.#node, child.#node);
            return child;
        }
        remove() { this.parentNode?.removeChild(this); }
        get checked() { return send('checked', this.#node); }
        set checked(value) { this.toggleAttribute('checked', value); }
        get disabled() { return this.hasAttribute('disabled'); }
        set disabled(value) { this.toggleAttribute('disabled', value); }
        toggleAttribute(name, force = !this.hasAttribute(name)) {
            if (!force)
                this.removeAttribute(name);
            else if (!this.hasAttribute(name))
                this.setAttribute(name, '');
            return Boolean(force);
        }
        get value() { return send('value', this.#node); }
        set value(value) { this.setAttribute('value', value); }
        get className() { return this.getAttribute('class') || ''; }
        set className(value) { this.setAttribute('class', value); }
        get textContent() { return send('text', this.#node); }
        set textContent(value) { send('setText', this.#node, value ?? ''); }
        getAttribute(name) { return send('get', this.#node, name); }
        hasAttribute(name) { return this.getAttribute(name) !== null; }
        setAttribute(name, value) {
            if (!/^(on|bind$)/i.test(name))
                send('set', this.#node, name, value);
        }
        removeAttribute(name) { send('remove', this.#node, name); }
        querySelector(selector) { return element(send('query', this.#node, selector)); }
        querySelectorAll(selector) { return send('all', this.#node, selector).map(element); }
    }

    globalThis.window = globalThis;
    const language = send('language', 0);
    window.navigator = Object.freeze({language, languages: Object.freeze([language]), userAgent: 'TelaOS/1'});
    globalThis.document = {
        createElement: name => element(send('create', 0, name)),
        getElementById: name => element(send('id', 0, name)),
        querySelector: selector => element(send('query', 0, selector)),
        querySelectorAll: selector => send('all', 0, selector).map(element),
        get body() { return this.querySelector('body'); },
        get documentElement() { return this.querySelector('html'); },
        title: send('title', 0),
        readyState: 'loading'
    };
    const log = (...args) => send('log', 0, args.join(' '));
    globalThis.console = {log, warn: log, error: log};
    const now = () => send('clock', 0);
    const timers = new Map();
    let serial = 0;
    function arm() {
        let delay = 0xffffffff;
        const time = now();
        for (const timer of timers.values())
            delay = Math.min(delay, Math.max(0, (timer.at - time) | 0));
        send('arm', delay);
    }
    function schedule(fn, delay, args, repeat) {
        if (typeof fn !== 'function')
            throw new TypeError('Expected function');
        if (timers.size >= 32)
            throw new RangeError('Too many timers');
        delay = Math.max(1, delay | 0);
        const id = ++serial;
        timers.set(id, {fn, args, at: now() + delay, repeat: repeat ? delay : 0});
        arm();
        return id;
    }
    window.setTimeout = (fn, delay, ...args) => schedule(fn, delay, args, false);
    window.setInterval = (fn, delay, ...args) => schedule(fn, delay, args, true);
    window.clearTimeout = window.clearInterval = id => { timers.delete(+id); arm(); };
    window.queueMicrotask = fn => Promise.resolve().then(fn).catch(log);
    window.performance = {now};
    window.requestAnimationFrame = fn => setTimeout(() => fn(now()), 16);
    window.cancelAnimationFrame = clearTimeout;
    Object.defineProperty(window, '__timers', {value() {
        const time = now();
        for (const [id, timer] of [...timers]) {
            if (!timers.has(id) || ((time - timer.at) | 0) < 0)
                continue;
            if (timer.repeat)
                timer.at = time + timer.repeat;
            else
                timers.delete(id);
            arm();
            try {
                timer.fn.apply(window, timer.args);
            } catch (error) {
                log(error);
            }
            // Let the engine drain Promise jobs before the next task.
            break;
        }
        arm();
    }});
    window.fetch = async (url, options = {}) => {
        const method = String(options.method || 'GET').toUpperCase();
        if (!['GET', 'POST'].includes(method) || (method === 'GET' && options.body != null))
            throw new TypeError('Expected GET or POST');
        const id = send('fetch', Number(method === 'POST'), url, options.body ?? '');
        let response;
        while (!(response = send('response', id)))
            await new Promise(resolve => setTimeout(resolve, 10));
        const {status, body} = response;
        let used = false;
        async function text() {
            if (used)
                throw new TypeError('Body already consumed');
            used = true;
            return body;
        }
        return {
            status, url: response.url, ok: status >= 200 && status < 300,
            get bodyUsed() { return used; }, text,
            json: async () => JSON.parse(await text())
        };
    };
    events(document, 0);
    events(window, 0);
    if (send('embedded', 0)) {
        const location = {
            get origin() { return send('origin', 0); },
            get href() { return send('location', 0); },
            set href(url) { send('assign', 0, url); },
            assign(url) { send('assign', 0, url); },
            reload() { send('reload', 0); },
            toString() { return this.href; }
        };
        Object.defineProperty(window, 'location', {
            get: () => location, set: url => location.assign(url)
        });
        document.location = location;
        Object.defineProperty(document, 'URL', {get: () => location.href});
        window.history = Object.freeze({
            back() { send('back', 0); },
            forward() { send('forward', 0); }
        });
        if (send('bridge', 0))
            window.TelaOS = Object.freeze({postMessage: data => send('post', 0, data)});
        Object.defineProperty(window, '__message', {
            value: data => fire('message', window, window, false, data)
        });
    }
    for (const name of ['onclick', 'oninput', 'onchange', 'onfocus', 'onblur', 'onload', 'onsubmit']) {
        const key = 'data-tela-js-' + name;
        for (const el of document.querySelectorAll('[' + key + ']')) {
            const target = name === 'onload' && el === document.body ? window : el;
            try {
                const fn = new Function('event', el.getAttribute(key));
                target[name] = function(event) {
                    if (fn.call(this, event) === false)
                        event.preventDefault();
                };
            } catch (error) {
                log(error);
            }
        }
    }
    Object.defineProperty(window, '__dispatch', {
        value(type, target, current, prevented) {
            const el = element(target);
            const here = element(current);
            let flags = fire(type, el, here, prevented);
            if (!(flags & 2) && here === (document.documentElement || document.body)) {
                flags |= fire(type, el, document, prevented || !!(flags & 1));
                if (!(flags & 2))
                    flags |= fire(type, el, window, prevented || !!(flags & 1));
            }
            return flags;
        }
    });
    Object.defineProperty(window, '__documentReady', {value() {
        document.readyState = 'interactive';
        fire('DOMContentLoaded', document, document);
        document.readyState = 'complete';
        fire('load', document, window);
    }});
})(globalThis.__dom);
)JS"
