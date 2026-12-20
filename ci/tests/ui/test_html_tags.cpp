/**
 * test_html_tags.cpp — standard HTML elements (MDN element reference), see docs/HTML_TAGS.md
 *
 * Tests:
 * - Parsing: void elements (<br>, <img>) and omitted end tags (<li>, <dd>) keep <state>/<script>
 * - Text: headings, inline formatting, entities, whitespace, <br>, <pre>, <xmp>, quotes, ruby
 * - Lists: bullets by depth, <ol start type reversed>, <li value>, <dl>
 * - Blocks: div/td with direct text, sections, figure, fieldset, details, dialog, table parts
 * - Forms: checkbox, radio, range, text/password/hidden/submit, textarea, progress, meter
 * - Hidden elements and fallback content (<video>, <audio>, <iframe>, unknown tags)
 * - Flow: HTML and unpositioned TelaOS widgets share one flow root; x/y widgets stay put
 * - A page without HTML builds exactly what it did before
 * - Live {var} in plain and formatted text, driven by Lua
 * - Colors: all CSS names; malformed markup (<td> without </td>, <p> before <div>, unknown tags)
 * - ui.setText() on HTML elements
 */

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "lvgl.h"
#include "lvgl_mock.h"
#include "core/core.h"
#include "core/state_store.h"
#include "engines/lua/lua_engine.h"
#include "ui/ui_html_internal.h"

using MW = LvglMock::Widget;

static int passed = 0, total = 0;
#define TEST(name) printf("  %-58s ", name); total++;
#define PASS() do { printf("✓\n"); passed++; } while (0)
#define FAIL(msg) do { printf("✗ %s\n", msg); } while (0)

// ============ Helpers ============

static void render(const char* html, bool document = false) {
    LvglMock::reset();
    LvglMock::create_screen(480, 480);
    g_core.store().clear();
    g_core.initDynamicApp(nullptr);
    g_core.app().setHtmlDocument(document);
    g_core.render(html);
}

static MW* byId(const char* id) { return LvglMock::g_screen ? LvglMock::g_screen->findById(id) : nullptr; }
static MW* byText(const char* t) { return LvglMock::g_screen ? LvglMock::g_screen->findByText(t) : nullptr; }

// Shown = neither it nor an ancestor is hidden
static bool shown(const MW* w) {
    for (; w; w = w->parent) {
        if (w->hidden) return false;
    }
    return true;
}

// Text a person sees under w: label texts in tree order, joined by one space. The words of an
// HTML line (a row-wrap line box) touch: each keeps its own space, H<sub>2</sub>O reads "H2O".
static void collect(const MW* w, std::string& out) {
    if (w->hidden) return;
    const bool line = w->flexFlow == LV_FLEX_FLOW_ROW_WRAP;
    std::string piece;
    if ((w->type == "Label" || w->type == "Checkbox") && !w->text.empty()) {
        piece = w->text;
    } else if (line) {
        for (auto* c : w->children) {
            std::string part;
            collect(c, part);
            piece += part;
        }
    }
    if (!piece.empty()) {
        if (!out.empty() && out.back() != ' ' && out.back() != '\n' && piece[0] != ' ') out += ' ';
        out += piece;
    }
    if (line) return;  // its children are in the piece
    for (auto* c : w->children) collect(c, out);
}

static std::string textOf(const MW* w) {
    std::string s;
    if (w) collect(w, s);
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

static void expectText(const char* name, const char* id, const char* want) {
    TEST(name) {
        std::string got = textOf(byId(id));
        if (got == want) PASS();
        else FAIL(("got \"" + got + "\"").c_str());
    }
}

static void expectTrue(const char* name, bool ok, const char* why = "") {
    TEST(name) {
        if (ok) PASS();
        else FAIL(why);
    }
}

// ============ Apps ============

static const char* APP_PARSE = R"HTML(
<app>
  <ui default="/m">
    <page id="m">
      <p id="lv">Count {count}</p>
      <p id="lv2">Count <b>{count}</b>!</p>
      <p id="lv3">Count {count}: <a href="/a">a</a> <a href="/b">b</a></p>
      <p>line<br>break</p>
      <img src="none.png">
      <hr>
      <ul id="ul"><li>one<li>two</ul>
      <input type="checkbox" id="flag" bind="flag">
      <label id="after">After the HTML</label>
    </page>
  </ui>
  <state>
    <int name="count" default="7"/>
    <string name="flag" default="true"/>
  </state>
  <script language="lua">
function bump() state.count = state.count + 1 end
  </script>
</app>
)HTML";

static const char* APP_TEXT = R"HTML(
<app><ui default="/m"><page id="m">
  <h1 id="h1">Title</h1>
  <h2 id="h2">Sub</h2>
  <h3 id="h3">Third</h3>
  <h4 id="h4">Small heading</h4>
  <h5 id="h5">Fifth</h5>
  <h6 id="h6">Sixth</h6>
  <section style="font-size: 20px"><h1 id="h1in20">In 20px text</h1></section>
  <p id="p1">Hello <b>bold</b> and <i>italic</i>, <code>x = 1</code>.</p>
  <p id="ent">&amp; &lt;tag&gt; &copy; &#8364; &#x41;</p>
  <p id="ws">  many    spaces
     and lines  </p>
  <p id="br">one<br>two</p>
  <p id="q"><q>quoted</q> <ruby>kan<rp>(</rp><rt>ji</rt><rp>)</rp></ruby></p>
  <p id="mix"><b>b</b><i>i</i><u>u</u><s>s</s><mark>m</mark><small>sm</small><sub>2</sub><sup>3</sup></p>
  <pre id="pre">
  keep
    this</pre>
  <xmp id="xmp"><b>raw</b></xmp>
  <listing id="lst">old <b>pre</b></listing>
  <blockquote id="bq">Quote</blockquote>
  <address id="adr">Street 1</address>
  <hr id="rule">
</page></ui></app>
)HTML";

// Raised and lowered text, text direction: <sup>, <sub>, <bdo>, dir
static const char* APP_TEXT_DIR = R"HTML(
<app><ui default="/m"><page id="m">
  <p id="e">E = mc<sup>2</sup>, H<sub>2</sub>O</p>
  <p id="bdo"><bdo dir="rtl">olleH</bdo>, <bdo dir="RTL">тевирП</bdo>!</p>
  <p id="rtl" dir="rtl">Right to left</p>
  <p id="rtlw" dir="rtl">Two <a href="/a">links</a> <a href="/b">here</a></p>
  <p id="midw" style="text-align: center">Two <a href="/a">links</a> <a href="/b">here</a></p>
  <p id="endw" style="text-align: right">Two <a href="/a">links</a> <a href="/b">here</a></p>
  <ul dir="rtl"><li>one<ul id="rin"><li>two</ul></ul>
  <table id="rtb" dir="rtl"><tr><td>1</td><td>2</td></tr></table>
</page></ui></app>
)HTML";

static const char* APP_LISTS = R"HTML(
<app><ui default="/m"><page id="m">
  <ul id="ul"><li id="apple">Apple<li>Pear<ul id="inner"><li>Inner</ul></ul>
  <ol id="ol" start="3"><li>c</li><li>d</li></ol>
  <ol id="olr" type="I" reversed><li>x</li><li>y</li><li>z</li></ol>
  <ol id="ola" type="a"><li value="27">aa</li></ol>
  <dl id="dl"><dt>T<dd>D</dl>
  <menu id="menu"><li>item</li></menu>
</page></ui></app>
)HTML";

static const char* APP_BLOCKS = R"HTML(
<app><ui default="/m"><page id="m">
  <div id="d1">Direct text</div>
  <div id="d2"><b>A</b> <i>B</i></div>
  <section id="sec"><header>Head</header><article><p>Body</p></article><footer>Foot</footer></section>
  <details id="det"><summary>More</summary><p>Secret</p></details>
  <details id="det2" open><summary>Open</summary><p>Shown</p></details>
  <details id="det3" open dir="rtl"><summary>Right</summary><p>Shown right</p></details>
  <dialog id="dlg"><p>Modal</p></dialog>
  <dialog id="dlg2" open><p>Visible modal</p></dialog>
  <table id="tbl">
    <caption>Cities</caption>
    <thead><tr><th>City</th></tr></thead>
    <tbody><tr><td>Moscow</td></tr></tbody>
  </table>
  <figure id="fig"><img id="im" src="pic.png" width="40" height="30"><figcaption>Cap</figcaption></figure>
  <fieldset id="fs"><legend id="lg">Group</legend>Inside</fieldset>
  <fieldset id="fs2"><p>No legend</p></fieldset>
</page></ui></app>
)HTML";

static const char* APP_FORMS = R"HTML(
<app><ui default="/m"><page id="m">
  <form id="form">
    <input type="checkbox" id="cb" checked>
    <input type="checkbox" id="cb2">
    <input type="radio" id="r1" name="g"> <input type="radio" id="r2" name="g" checked>
    <input type="range" id="rng" min="0" max="10" value="7">
    <input type="text" id="txt" placeholder="Name">
    <input type="password" id="pw">
    <input type="hidden" id="hid" value="x">
    <input type="submit" id="go" value="Go">
    <textarea id="ta" rows="3">Hi &amp; bye</textarea>
    <progress id="pg" value="0.25"></progress>
    <meter id="mt" min="0" max="10" value="5"></meter>
    <select id="sel"><option value="a">A</option><option value="b">B</option></select>
    <input id="tela" bind="name"/>
    <input checked type="checkbox" id="cb3">
    <input disabled id="off" type="checkbox">
    <input type="text" id="small" size="10"> <input type="email" id="sized" w="300">
    <textarea id="wide" cols="30" rows="1"></textarea>
    <input id="placed" x="10" y="300"/>
    <input type="text" id="full" w="100%"> <input type="checkbox" id="after">
    <select id="selw" w="200"><option>W</option></select>
    <select id="selx" x="10" y="340"><option>P</option></select>
  </form>
</page></ui></app>
)HTML";

// Form attributes: <option selected/disabled>, maxlength, readonly, step, fieldset disabled
static const char* APP_FORM_ATTRS = R"HTML(
<app><ui default="/m"><page id="m">
  <form>
    <select id="lang"><option value="en">English</option><option value="ru" selected>Russian</option></select>
    <select id="first"><option disabled>None</option><option>One</option><option>Two</option></select>
    <select id="loose"><option>X<option>Y</select>
    <input type="text" id="code" maxlength="4">
    <textarea id="memo" maxlength="20" readonly>fixed</textarea>
    <input type="range" id="steps" min="0" max="10" step="5" value="3">
    <input type="text" id="off" disabled>
    <fieldset disabled id="fs"><legend>Off</legend>
      <input type="checkbox" id="fcb"> <input type="text" id="ftx"> <input type="range" id="frg">
    </fieldset>
    <label for="fcb" id="lfor">Agree</label>
    <button id="bdis" disabled>Stop</button>
    <input type="submit" value="Sent" disabled>
  </form>
</page></ui></app>
)HTML";

static const char* APP_HIDDEN = R"HTML(
<app><ui default="/m"><page id="m">
  <main id="mn">
    <template><p>tpl</p></template>
    <noscript>nos</noscript>
    <head><title>ttl</title></head>
    <video id="vid" src="a.mp4">No video</video>
    <audio id="aud" src="a.mp3"></audio>
    <iframe id="ifr" src="https://example.com" title="Site"></iframe>
    <svg id="svg"><circle r="1"/></svg>
    <blink>Unknown</blink>
    <slot>Slotted</slot>
  </main>
</page></ui></app>
)HTML";

// Table, canvas and meter attributes: colspan, width/height, optimum
static const char* APP_MORE_ATTRS = R"HTML(
<app><ui default="/m"><page id="m">
  <table id="tb"><tr><td colspan="2" id="wide">A</td><td id="one">B</td></tr></table>
  <canvas id="cv" width="120" height="60"></canvas>
  <p><meter id="good" min="0" max="10" low="3" high="7" optimum="1" value="1"></meter>
     <meter id="soso" min="0" max="10" low="3" high="7" optimum="1" value="5"></meter>
     <meter id="bad" min="0" max="10" low="3" high="7" optimum="1" value="9"></meter>
     <meter id="edge" min="0" max="10" low="3" high="7" optimum="1" value="3"></meter>
     <meter id="mid" min="0" max="10" low="3" high="7" value="9"></meter></p>
</page></ui></app>
)HTML";

static const char* APP_FLOW = R"HTML(
<app><ui default="/m"><page id="m">
  <!-- a comment > with a bracket -->
  <style>.hot { color: #FF0000; }</style>
  <p id="para" class="hot">Para</p>
  <label id="free">Free</label>
  <label id="pinned" x="10" y="20">Pinned</label>
  <button id="btn">Btn</button>
  <button id="pbtn" x="10" y="200">Placed</button>
  <list id="glist" grow="3"><item>one</item></list>
  <div id="gdiv" grow="2">box</div>
  <div flex="column" h="100"><label id="glbl" grow="1">grows</label></div>
  Tail <b>text</b> <i>here</i>
</page></ui></app>
)HTML";

static const char* APP_EDGE = R"HTML(
<app><ui default="/m"><page id="m">
  <style>.warm { color: orange; } .leaf { color: green; }</style>
  <p id="warm" class="warm">warm</p>
  <p id="leaf" class="leaf">leaf</p>
  <table id="cells"><tr><td>a<td>b</tr><tr><td>c</td></tr></table>
  <p id="pdiv">before<div id="blk">block</div>
  <th>stray header</th>
  <my-widget>custom</my-widget> element
</page></ui></app>
)HTML";

static const char* APP_SETTEXT = R"HTML(
<app><ui default="/m"><page id="m">
  <p id="plain">old</p>
  <p id="rich">old <b>bold</b></p>
  <ul><li id="li1">old item</li></ul>
  <section id="sec"><p>a</p><p>b</p></section>
  <input type="checkbox" id="cb">
  <progress id="pg" value="0.5"></progress>
  <hr id="rule">
  <dialog id="dlg" open><p>old dialog</p></dialog>
</page></ui></app>
)HTML";

// HTML inside TelaOS labels and buttons
static const char* APP_RICH = R"HTML(
<app><ui default="/m"><page id="m">
  <label id="rl">Name <i>(optional)</i></label>
  <label id="rc"><input type="checkbox" id="rcb"> Remember me</label>
  <label id="rp" x="10" y="400">Placed <b>bold</b></label>
  <button id="rb"><b>Save</b> now</button>
  <button id="ri"><img src="pic.png"> Pic</button>
  <button id="rlb"><label font="32">Big</label></button>
</page></ui></app>
)HTML";

static const char* APP_TELA = R"HTML(
<app><ui default="/m"><page id="m">
  <!-- TelaOS only: nothing here may change -->
  <label id="a" x="1" y="2">A</label>
  <label id="b">B</label>
  <div id="box" w="100" h="50"><label id="c">C</label></div>
</page></ui></app>
)HTML";

// ============ Lua for live bindings ============

static LuaEngine* g_eng = nullptr;

static bool loadWithLua(LuaEngine& engine, const char* html) {
    render(html);
    engine.shutdown();
    for (int i = 0; i < g_core.stateCount(); i++) {
        const char* n = g_core.stateVarName(i);
        const char* d = g_core.stateVarDefault(i);
        if (n) engine.setState(n, d ? d : "");
    }
    engine.init();
    for (int i = 0; i < g_core.stateCount(); i++) {
        const char* n = g_core.stateVarName(i);
        const char* d = g_core.stateVarDefault(i);
        if (n) engine.setState(n, d ? d : "");
    }
    g_eng = &engine;
    g_core.setOnClickHandler([](const char* f) { if (g_eng) g_eng->call(f); });
    engine.onStateChange([](const char* k, const char* v) { ui_update_bindings(k, v); });
    const char* code = g_core.scriptCode();
    return (code && code[0]) ? engine.execute(code) : false;
}

// ============ Tests ============

int main() {
    printf("=== HTML TAGS TESTS ===\n\n");

    printf("Standalone HTML, followed by a BAX application:\n");
    render(R"(<html><head><title>metadata</title><script>error('head')</script></head>
              <body><app><state><var name="n" value="4"/></state>
              <script>const s = '</scripture><p id="leak">leak</p>';</script>
              <H1 ID=heading>Document</H1><p id="literal">Value {n}</p>
              <script lang="lua">error('body')</script></app></body></html>)", true);
    expectText("case-insensitive HTML", "heading", "Document");
    expectText("literal braces", "literal", "Value {n}");
    expectTrue("scripts and title are not rendered", !byId("leak") && !byText("metadata"), "metadata shown");
    expectTrue("no application script", !g_core.scriptCode()[0], "script loaded");
    expectTrue("no application state", g_core.stateCount() == 0, "state loaded");

    printf("Parsing: void elements and omitted end tags:\n");
    LuaEngine engine;
    const bool luaOk = loadWithLua(engine, APP_PARSE);
    expectTrue("<script> still found after <br>, <img>, <input>", luaOk && strstr(g_core.scriptCode(), "function bump"),
               "no script");
    expectTrue("<state> still found (count = 7)", g_core.store().getAsString("count") == "7", "no state");
    expectText("<li> without </li>", "ul", "• one • two");
    expectTrue("checkbox bound to state (flag = true)", byId("flag") && byId("flag")->checked, "unchecked");
    expectTrue("TelaOS label after the HTML is built", byId("after") != nullptr, "missing");

    printf("\nLive {var}:\n");
    expectText("plain text binding", "lv", "Count 7");
    expectText("binding inside formatted text", "lv2", "Count 7!");
    expectText("binding in a line with two links", "lv3", "Count 7: a b");
    engine.call("bump");
    expectText("plain text after Lua bump()", "lv", "Count 8");
    expectText("formatted text after Lua bump()", "lv2", "Count 8!");
    expectText("line with two links after Lua bump()", "lv3", "Count 8: a b");
    engine.shutdown();
    g_eng = nullptr;

    printf("\nText:\n");
    render(APP_TEXT);
    {
        MW* h1 = byId("h1");
        MW* h2 = byId("h2");
        MW* h4 = byId("h4");
        expectTrue("h1: 2em, 32px white", h1 && h1->text == "Title" && h1->fontSize == 32 && h1->color == 0xFFFFFF);
        expectTrue("h2: 1.5em, 24px #DDDDDD", h2 && h2->fontSize == 24 && h2->color == 0xDDDDDD);
        expectTrue("h4: 1em, 16px", h4 && h4->fontSize == 16);
        // a browser's 18.72, 13.28 and 10.72px: the nearest size there is
        MW* h3 = byId("h3");
        MW* h5 = byId("h5");
        MW* h6 = byId("h6");
        expectTrue("h3: 1.17em, 18px", h3 && h3->fontSize == 18);
        expectTrue("h5: 0.83em, 14px", h5 && h5->fontSize == 14);
        expectTrue("h6: 0.67em, 12px", h6 && h6->fontSize == 12);
        MW* in20 = byId("h1in20");
        expectTrue("h1 in 20px text: 2em, 40px", in20 && in20->fontSize == 40);
    }
    expectText("inline formatting keeps the words", "p1", "Hello bold and italic, x = 1.");
    expectText("entities", "ent", "& <tag> © € A");
    expectText("whitespace collapses", "ws", "many spaces and lines");
    expectText("<br>", "br", "one\ntwo");
    expectText("<q> quotes, <ruby> with <rt>", "q", "“quoted” kan(ji)");
    expectText("adjacent inline elements", "mix", "biusmsm23");
    expectText("<pre> keeps whitespace", "pre", "  keep\n    this");
    expectText("<xmp> shows tags literally", "xmp", "<b>raw</b>");
    expectText("<listing> parses tags, like <pre>", "lst", "old pre");
    expectText("<blockquote>", "bq", "Quote");
    expectText("<address>", "adr", "Street 1");
    expectTrue("<hr>", byId("rule") != nullptr);

    printf("\nRaised text, direction:\n");
    render(APP_TEXT_DIR);
    expectText("<sup>, <sub>: the words stay as written", "e", "E = mc2, H2O");
    {
        std::vector<const MW*> twos;  // the 2 of mc², then the 2 of H₂O
        if (const MW* e = byId("e")) {
            for (const MW* c : e->children) {
                if (c->text == "2") twos.push_back(c);
            }
        }
        expectTrue("<sup>, <sub>: smaller, 14px in 16px text (13.33 in a browser)",
                   twos.size() == 2 && twos[0]->fontSize == 14 && twos[1]->fontSize == 14);
        // a browser's: up a third of the text around and 1px, down a fifth and 1px (16px: 6.33, 4.2),
        // off the baseline the line puts the word on
        expectTrue("<sup> 6px up, <sub> 4px down",
                   twos.size() == 2 && twos[0]->translateY == -6 && twos[1]->translateY == 4);
        // the room for them is their line's, made after a layout (real LVGL: tela_html.sim, the line
        // with sub and sup is 26px high, as in a browser): flex puts the words at the top of their line
        expectTrue("the words of a line wait at its top to be lined up on its baseline",
                   byId("e") && byId("e")->flexCrossAlign == LV_FLEX_ALIGN_START);
    }
    expectText("<bdo dir=rtl>: letters right to left, Cyrillic too", "bdo", "Hello, Привет!");
    expectTrue("dir=rtl: the line sits at the right", byId("rtl") && byId("rtl")->textAlignH == 2 &&
               byId("rtl")->baseDir == LV_BASE_DIR_RTL);
    expectTrue("dir=rtl, words with links: at the right, in their order",
               byId("rtlw") && byId("rtlw")->flexMainAlign == LV_FLEX_ALIGN_END &&
               byId("rtlw")->baseDir == LV_BASE_DIR_LTR);
    expectText("dir=rtl, words with links: text unchanged", "rtlw", "Two links here");
    expectTrue("a line of words starts at the start", byId("e") && byId("e")->flexMainAlign == LV_FLEX_ALIGN_START);
    expectTrue("text-align: center: a line of links in the middle",
               byId("midw") && byId("midw")->flexMainAlign == LV_FLEX_ALIGN_CENTER);
    expectTrue("text-align: right: a line of links at the right",
               byId("endw") && byId("endw")->flexMainAlign == LV_FLEX_ALIGN_END);
    expectTrue("dir=rtl list: a nested list is indented from the right",
               byId("rin") && byId("rin")->padRight > 0 && byId("rin")->padLeft == 0);
    expectTrue("<table dir=rtl>: rows go right to left", byId("rtb") && byId("rtb")->baseDir == LV_BASE_DIR_RTL);

    printf("\nLists:\n");
    render(APP_LISTS);
    expectText("<ul> bullets by depth", "ul", "• Apple • Pear – Inner");
    expectText("<ol start=3>", "ol", "3. c 4. d");
    expectText("<ol type=I reversed>", "olr", "III. x II. y I. z");
    expectText("<ol type=a>, <li value=27>", "ola", "aa. aa");
    expectText("<dl> with omitted end tags", "dl", "T D");
    expectText("<menu>", "menu", "• item");
    {
        // as in a browser: 40px on the side lines start, nested lists too; items one under
        // another; the marker outside its item, in that padding, its text at the item's edge
        MW* ul = byId("ul");
        MW* inner = byId("inner");
        MW* apple = byId("apple");
        MW* marker = apple && !apple->children.empty() ? apple->children[0] : nullptr;
        expectTrue("<ul>: padding 40 at the left, no room between items",
                   ul && ul->padLeft == 40 && ul->padRight == 0 && ul->padRow == 0);
        expectTrue("a nested <ul>: 40 again", inner && inner->padLeft == 40);
        expectTrue("the marker: out of the item's layout, at its left, text at the right",
                   marker && marker->text == "\xE2\x80\xA2" && marker->ignoreLayout &&
                   marker->alignType == LV_ALIGN_TOP_LEFT && marker->alignOfsX == -45 && marker->textAlignH == 2);
    }

    printf("\nBlocks:\n");
    render(APP_BLOCKS);
    expectText("text right inside a <div>", "d1", "Direct text");
    expectText("inline tags right inside a <div>: one line", "d2", "A B");
    expectText("sections", "sec", "Head Body Foot");
    expectTrue("<details> closed: body hidden", byText("Secret") && !shown(byText("Secret")));
    expectTrue("<details> closed: summary shown", byText("More") && shown(byText("More")));
    expectTrue("<details open>: body shown", byText("Shown") && shown(byText("Shown")));
    {
        // a browser's: the marker is inside the summary, before its text (16.94px in 16px text);
        // what is in <details> is not indented
        const MW* sum = byText("Open");
        expectTrue("<summary>: its text 17px in, the marker in that room", sum && sum->padLeft == 17 && sum->padRight == 0);
        const MW* right = byText("Right");
        expectTrue("<summary> in dir=rtl: the room on the right", right && right->padRight == 17 && right->padLeft == 0);
        int indent = 0;
        for (const MW* w = byText("Shown"); w && w != byId("det2"); w = w->parent) indent += w->padLeft;
        expectTrue("<details> content: not indented", byText("Shown") && indent == 0);
    }
    expectTrue("<dialog> closed: hidden", byText("Modal") && !shown(byText("Modal")));
    expectTrue("<dialog open>: shown", byText("Visible modal") && shown(byText("Visible modal")));
    expectText("table: <caption>, <thead>/<th>, <td> text", "tbl", "Cities City Moscow");
    {
        MW* im = byId("im");
        expectTrue("<img width height> -> image 40x30", im && im->w == 40 && im->h == 30);
    }
    expectText("<figure> with <figcaption>", "fig", "Cap");
    expectText("<fieldset> with <legend>", "fs", "Group Inside");
    expectTrue("<legend>: as wide as its text, 2px aside, the fieldset's 6px under it", byId("lg") &&
               byId("lg")->w == LV_SIZE_CONTENT && byId("lg")->padLeft == 2 && byId("lg")->padRight == 2 &&
               byId("lg")->marginBottom == 6);
    expectTrue("<fieldset> with a legend: on its top edge, the border drawn round it", byId("fs") &&
               byId("fs")->padTop == 0 && byId("fs")->padLeft == 14 && byId("fs")->padBottom == 12 &&
               byId("fs")->borderSide == LV_BORDER_SIDE_NONE);
    expectTrue("<fieldset> without one: its border and padding as they were", byId("fs2") &&
               byId("fs2")->padTop == 6 && byId("fs2")->padLeft == 12 && byId("fs2")->borderWidth == 2 &&
               byId("fs2")->borderSide != LV_BORDER_SIDE_NONE);

    printf("\nForms:\n");
    render(APP_FORMS);
    expectTrue("checkbox checked", byId("cb") && byId("cb")->checked);
    expectTrue("checkbox: a browser's box, 13x13", byId("cb") && byId("cb")->w == 13 && byId("cb")->h == 13);
    expectTrue("radio: a browser's box, 13x13", byId("r1") && byId("r1")->w == 13 && byId("r1")->h == 13);
    // each of them has a space and a widget after it: the space is its margin too (the mock's, 4px)
    expectTrue("checkbox: a browser's margins, 3px 3px 3px 4px, and the space", byId("cb") &&
               byId("cb")->marginTop == 3 && byId("cb")->marginRight == 3 + 4 && byId("cb")->marginBottom == 3 &&
               byId("cb")->marginLeft == 4);
    expectTrue("radio: a browser's margins, 3px 3px 0 5px, and the space", byId("r1") && byId("r1")->marginTop == 3 &&
               byId("r1")->marginRight == 3 + 4 && byId("r1")->marginBottom == 0 && byId("r1")->marginLeft == 5);
    {
        const MW* row = byId("cb") ? byId("cb")->parent : nullptr;
        bool lone = false;  // a word of only spaces in the line of the widgets
        for (const MW* c : row ? row->children : std::vector<MW*>{})
            lone = lone || (c->type == "Label" && c->text == " ");
        expectTrue("a space between two widgets: no word of its own", row && !lone);
        expectTrue("a row of words: its lines touch, as a browser's", row && row->padRow == 0);
        // a 100% wide field takes its line: the line breaks after it, and the space with it, as a
        // browser's; nor does the field get the space (LVGL would take a margin off its width in %)
        const MW* full = byId("full");
        const MW* after = byId("after");
        expectTrue("a space after a 100% wide field: gone at the break, the next widget's margin its own",
                   full && after && full->marginRight == 0 && after->marginLeft == 4);
    }
    expectTrue("checkbox unchecked", byId("cb2") && !byId("cb2")->checked);
    expectTrue("radio checked attribute", byId("r2") && byId("r2")->checked && byId("r1") && !byId("r1")->checked);
    {
        MW* r = byId("rng");
        expectTrue("range -> slider 0..10 = 7", r && r->minValue == 0 && r->maxValue == 10 && r->curValue == 7);
    }
    expectTrue("text input placeholder", byId("txt") && byId("txt")->placeholder == "Name");
    expectTrue("password input", byId("pw") && byId("pw")->password);
    expectTrue("hidden input builds nothing", byId("hid") == nullptr);
    expectText("submit button with value", "go", "Go");
    expectTrue("<input type=submit>: a browser's button too", byId("go") && byId("go")->padLeft == 6 &&
               byId("go")->padTop == 1 && byId("go")->borderWidth == 2);
    expectTrue("textarea content", byId("ta") && byId("ta")->text == "Hi & bye");
    expectTrue("<input type=text>: a browser's field, 210x21, 2px border, 2px padding aside",
               byId("txt") && byId("txt")->w == 210 && byId("txt")->h == 21 && byId("txt")->borderWidth == 2 &&
                   byId("txt")->padLeft == 2);
    expectTrue("<input size=10>: 8px a character, 130 wide", byId("small") && byId("small")->w == 130 &&
               byId("small")->h == 21);
    expectTrue("<input w=300>: w= over the browser's width", byId("sized") && byId("sized")->w == 300 &&
               byId("sized")->h == 21);
    expectTrue("<textarea rows=3>: 20 columns, 182x51, 1px border", byId("ta") && byId("ta")->w == 182 &&
               byId("ta")->h == 51 && byId("ta")->borderWidth == 1);
    expectTrue("<textarea cols=30 rows=1>: 262x21", byId("wide") && byId("wide")->w == 262 && byId("wide")->h == 21);
    expectTrue("<input x= y=>: placed by TelaOS, TelaOS's size", byId("placed") && byId("placed")->w == 150 &&
               byId("placed")->h == 40);
    expectTrue("progress 0.25 -> 250/1000", byId("pg") && byId("pg")->curValue == 250);
    expectTrue("meter 5 of 0..10 -> 500/1000", byId("mt") && byId("mt")->curValue == 500);
    expectTrue("<progress>: a browser's 160x16", byId("pg") && byId("pg")->w == 160 && byId("pg")->h == 16);
    expectTrue("<meter>: a browser's 80x16", byId("mt") && byId("mt")->w == 80 && byId("mt")->h == 16);
    {
        MW* r = byId("rng");
        expectTrue("<input type=range>: a browser's 129x16, margin 2px, and the space", r && r->w == 129 &&
                   r->h == 16 && r->marginTop == 2 && r->marginRight == 2 + 4 && r->marginBottom == 2 &&
                   r->marginLeft == 2);
    }
    expectTrue("select stays TelaOS dropdown", byId("sel") && byId("sel")->type == "Dropdown");
    expectTrue("<select>: a browser's, 19 high, 1px border, 14px text", byId("sel") && byId("sel")->h == 19 &&
               byId("sel")->borderWidth == 1 && byId("sel")->fontSize == 14);
    expectTrue("<select w=200>: w= over the browser's width", byId("selw") && byId("selw")->w == 200 &&
               byId("selw")->h == 19);
    expectTrue("<select x= y=>: placed by TelaOS, TelaOS's size", byId("selx") && byId("selx")->h != 19 &&
               byId("selx")->borderWidth != 1);
    expectTrue("input without type= stays TelaOS input", byId("tela") && byId("tela")->type == "TextArea");
    expectTrue("checked before type=: still a checked checkbox", byId("cb3") && byId("cb3")->checked);
    expectTrue("disabled before id=: the id is kept", byId("off") != nullptr);

    printf("\nForm attributes:\n");
    render(APP_FORM_ATTRS);
    expectTrue("<option selected> is chosen at the start", byId("lang") && byId("lang")->curValue == 1);
    expectTrue("<option disabled> is skipped at the start", byId("first") && byId("first")->curValue == 1);
    expectTrue("</option> may be left out", byId("loose") && byId("loose")->text == "X\nY");
    expectTrue("<input maxlength>", byId("code") && byId("code")->maxLength == 4);
    expectTrue("<textarea maxlength readonly>: limit and text", byId("memo") && byId("memo")->maxLength == 20 &&
               byId("memo")->text == "fixed");
    expectTrue("<input type=range step>: 3 snaps to 5", byId("steps") && byId("steps")->curValue == 5);
    expectTrue("<input disabled> (text)", byId("off") && byId("off")->disabled);
    expectTrue("<fieldset disabled>: every control inside is off",
               byId("fcb") && byId("fcb")->disabled && byId("ftx") && byId("ftx")->disabled &&
               byId("frg") && byId("frg")->disabled);
    expectTrue("<label for> is still a label", byId("lfor") && textOf(byId("lfor")) == "Agree");
    expectTrue("<button disabled>: the bare HTML attribute", byId("bdis") && byId("bdis")->disabled);
    expectTrue("<input type=submit disabled> without an id",
               byText("Sent") && byText("Sent")->parent && byText("Sent")->parent->disabled);

    printf("\nHidden and fallback content:\n");
    render(APP_HIDDEN);
    expectText("template/noscript/head hidden, fallbacks shown", "mn",
               "No video [audio] [iframe] Site [svg] Unknown Slotted");

    printf("\nTable, canvas, meter attributes:\n");
    render(APP_MORE_ATTRS);
    expectTrue("<td colspan=2>: two shares of the row", byId("wide") && byId("wide")->flexGrow == 2 &&
               byId("one") && byId("one")->flexGrow == 1);
    const MW* cv = byId("cv");
    const std::string cvSize = cv ? std::to_string(cv->w) + "x" + std::to_string(cv->h) : "no canvas";
    expectTrue("<canvas width height>", cv && cv->w == 120 && cv->h == 60, cvSize.c_str());
    const auto bar = [](const char* id) { return byId(id) ? byId(id)->bgcolor : 0u; };
    expectTrue("<meter optimum>: in its part green", bar("good") == lv_color_hex(0x81C784).full);
    expectTrue("<meter optimum>: next part yellow", bar("soso") == lv_color_hex(0xFFD54F).full);
    expectTrue("<meter optimum>: far part red", bar("bad") == lv_color_hex(0xE57373).full);
    expectTrue("<meter optimum>: on a boundary, the part nearer the optimum",
               bar("edge") == lv_color_hex(0x81C784).full);
    expectTrue("<meter> without optimum: outside [low, high] yellow, as before",
               bar("mid") == lv_color_hex(0xFFD54F).full);

    printf("\nFlow:\n");
    render(APP_FLOW);
    {
        MW* para = byId("para");
        MW* free = byId("free");
        MW* pinned = byId("pinned");
        MW* btn = byId("btn");
        MW* page = LvglMock::g_screen->first("Container");
        MW* root = para ? para->parent : nullptr;
        expectTrue("HTML goes into one flow root on the page", root && root->parent == page);
        expectTrue("TelaOS label without x/y joins the flow", free && free->parent == root);
        expectTrue("TelaOS button without x/y joins the flow", btn && btn->parent == root);
        // a browser's: 13.33px text (drawn at 14), 1px 6px of padding, a 2px border
        expectTrue("...as large as a browser's: 1px 6px, a 2px border, 14px text",
                   btn && btn->padTop == 1 && btn->padBottom == 1 && btn->padLeft == 6 && btn->padRight == 6 &&
                   btn->borderWidth == 2 && btn->fontSize == 14);
        const MW* placed = byId("pbtn");
        expectTrue("a button placed by x/y: as TelaOS draws it",
                   placed && placed->borderWidth == 0 && placed->padTop == 0 && placed->fontSize != 14);
        expectTrue("TelaOS label with x/y stays on the page", pinned && pinned->parent == page);
        expectTrue("text right inside the page: one line", byText("Tail text here") != nullptr);
        expectTrue("comment with '>' leaves no text", textOf(page).find("bracket") == std::string::npos);
        expectTrue("<style> in the page applies to class", para && para->color == 0xFF0000);
        // a flow box is a block, not a flex row of a TelaOS layout: grow= would size the widget
        // from the box's own content height, a loop
        expectTrue("grow= on a TelaOS widget in the flow: none", byId("glist") && byId("glist")->flexGrow == 0);
        expectTrue("grow= on a TelaOS div in the flow: none", byId("gdiv") && byId("gdiv")->flexGrow == 0);
        expectTrue("grow= in a TelaOS flex div: kept", byId("glbl") && byId("glbl")->flexGrow == 1);
    }

    printf("\nColors:\n");
    expectTrue("named color attribute: teal", parse_color("teal") == 0x008080);
    expectTrue("named colors ignore case: RebeccaPurple", parse_color("RebeccaPurple") == 0x663399);
    expectTrue("hex colors unchanged", parse_color("#123456") == 0x123456 && parse_color("#abc") == 0xAABBCC);
    expectTrue("is_color: names and hex yes, junk no",
               is_color("navy") && is_color("#fff") && is_color("#a1b2c3") && !is_color("notacolor") &&
                   !is_color("#12") && !is_color(""));

    printf("\nMalformed and edge markup:\n");
    render(APP_EDGE);
    expectTrue("CSS class with a color name (orange)", byId("warm") && byId("warm")->color == 0xFFA500);
    expectTrue("CSS green is #008000, as in browsers", byId("leaf") && byId("leaf")->color == 0x008000);
    expectText("<td> without </td> ends at the next <td>", "cells", "a b c");
    expectText("<p> ends where a <div> starts", "pdiv", "before");
    expectText("the <div> after it is its own block", "blk", "block");
    expectTrue("<th> outside a table is text", byText("stray header") != nullptr);
    expectTrue("unknown element in text shows its content", byText("custom element") != nullptr);

    printf("\nui.setText() on HTML elements:\n");
    render(APP_SETTEXT);
    g_core.setText("plain", "new");
    g_core.setText("rich", "new rich");
    g_core.setText("li1", "new item");
    g_core.setText("sec", "replaced");
    g_core.setText("cb", "Agree");
    g_core.setText("pg", "ignored");
    g_core.setText("rule", "ignored");
    g_core.setText("dlg", "new dialog");
    expectText("paragraph", "plain", "new");
    expectText("formatted paragraph", "rich", "new rich");
    expectText("<li>: text replaced, marker kept", "li1", "• new item");
    expectText("block: content replaced, like textContent", "sec", "replaced");
    expectText("checkbox label", "cb", "Agree");
    expectTrue("progress keeps its value", byId("pg") && byId("pg")->curValue == 500);
    expectTrue("<hr> takes no text", byId("rule") && byId("rule")->text.empty());
    expectTrue("<dialog>: its window gets the text", byText("new dialog") && !byText("old dialog"));

    printf("\nHTML inside labels and buttons:\n");
    render(APP_RICH);
    expectText("<label> with <i> inside: text, no tags", "rl", "Name (optional)");
    expectTrue("<label> with a checkbox inside: its text", textOf(byId("rc")).find("Remember me") != std::string::npos,
               textOf(byId("rc")).c_str());
    {
        const MW* cb = byId("rcb");
        bool inside = false;
        for (const MW* w = cb; w; w = w->parent) inside = inside || w == byId("rc");
        expectTrue("<label> with a checkbox inside: the checkbox is in it", cb && inside);
    }
    expectText("positioned <label> with <b>: text, no tags", "rp", "Placed bold");
    expectTrue("positioned <label>: stays where x/y say", byId("rp") && byId("rp")->x == 10 && byId("rp")->y == 400);
    expectText("<button> with <b> inside: text, no tags", "rb", "Save now");
    {
        const MW* b = byId("ri");
        bool icon = false;
        if (b) {
            for (const MW* c : b->children) icon = icon || c->type == "Image";
        }
        expectTrue("<button> with <img> inside: the picture is its icon", icon);
        expectText("<button> with <img> inside: the text after it", "ri", "Pic");
    }
    expectTrue("<button><label font=32> still sets the button's font",
               byId("rlb") && byText("Big") && byText("Big")->fontSize == 32);

    printf("\nTelaOS page without HTML:\n");
    render(APP_TELA);
    {
        MW* page = LvglMock::g_screen->first("Container");
        expectTrue("page holds exactly its 3 widgets", page && page->children.size() == 3);
        expectTrue("labels stay on the page", byId("a") && byId("a")->parent == page && byId("b")->parent == page);
        expectTrue("div content untouched", byId("c") && byId("c")->parent == byId("box"));
    }

    printf("\n");
    if (passed == total) {
        printf("=== ALL %d HTML TAGS TESTS PASSED ===\n", total);
        return 0;
    }
    printf("=== %d of %d HTML TAGS TESTS PASSED ===\n", passed, total);
    return 1;
}
