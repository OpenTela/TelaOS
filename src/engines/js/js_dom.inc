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
                if (id)
                    send('listen', id, name);
                types.set(name, new Map());
            }
            if (!types.get(name).has(fn))
                types.get(name).set(fn, Boolean(options && options.once));
        };
        target.removeEventListener = (name, fn) => types.get(name)?.delete(fn);
        for (const name of ['click', 'input', 'change', 'focus', 'blur', 'load', 'message']) {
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
            stopPropagation() { flags |= 2; }
        };
        for (const [fn, once] of [...fns]) {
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
        get value() { return send('value', this.#node); }
        set value(value) { this.setAttribute('value', value); }
        get className() { return this.getAttribute('class') || ''; }
        set className(value) { this.setAttribute('class', value); }
        get textContent() { return send('text', this.#node); }
        set textContent(value) { send('setText', this.#node, value ?? ''); }
        getAttribute(name) { return send('get', this.#node, name); }
        hasAttribute(name) { return this.getAttribute(name) !== null; }
        setAttribute(name, value) { send('set', this.#node, name, value); }
        removeAttribute(name) { send('remove', this.#node, name); }
        querySelector(selector) { return element(send('query', this.#node, selector)); }
        querySelectorAll(selector) { return send('all', this.#node, selector).map(element); }
    }

    globalThis.window = globalThis;
    globalThis.document = {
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
    events(document, 0);
    events(window, 0);
    if (send('embedded', 0)) {
        const location = {
            get href() { return send('location', 0); },
            set href(url) { send('assign', 0, url); },
            assign(url) { send('assign', 0, url); },
            reload() { send('reload', 0); },
            toString() { return this.href; }
        };
        Object.defineProperty(window, 'location', {
            get: () => location, set: url => location.assign(url)
        });
        window.history = Object.freeze({
            back() { send('back', 0); },
            forward() { send('forward', 0); }
        });
        window.TelaOS = Object.freeze({postMessage: data => send('post', 0, data)});
        Object.defineProperty(window, '__message', {
            value: data => fire('message', window, window, false, data)
        });
    }
    for (const name of ['onclick', 'oninput', 'onchange', 'onfocus', 'onblur', 'onload']) {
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
        value: (type, target, current, prevented) => fire(type, element(target), element(current), prevented)
    });
    Object.defineProperty(window, '__documentReady', {value() {
        document.readyState = 'interactive';
        fire('DOMContentLoaded', document, document);
        document.readyState = 'complete';
        fire('load', document, window);
    }});
})(globalThis.__dom);
)JS"
