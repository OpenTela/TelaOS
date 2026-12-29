#include "ui/ui_web_history.h"
#include "ui/ui_web_loader.h"
#include <cassert>
#include <cstdio>

using namespace UI::WebView;

static Page page(const char* url) {
    Page result;
    result.url = url;
    return result;
}

static void cancelledThenBranched() {
    NavigationHistory history;
    assert(history.empty() && !history.canGoBack() && !history.canGoForward());
    assert(!history.destination(Command::Reload));
    assert(!history.commit(Command::Back));
    history.push(page("a"));
    history.push(page("b"));
    history.push(page("c"));
    history.commit(Command::Back);
    // Neither a pending load nor its cancellation commits the destination.
    assert(history.destination(Command::Back)->url == "a");
    assert(history.destination(Command::Forward)->url == "c");
    assert(history.current().url == "b");
    assert(history.canGoBack() && history.canGoForward());
    history.push(page("d"));
    assert(!history.canGoForward());
    history.commit(Command::Back);
    assert(history.current().url == "b");
    assert(history.destination(Command::Forward)->url == "d");
    history.pushFragment("b#heading");
    assert(!history.destination(Command::Forward));
    assert(!history.commit(Command::Forward));
    assert(history.current().url == "b#heading");
}

static void fragmentOfPostResponse() {
    NavigationHistory history;
    auto reply = Page::fromPost("result");
    reply.local = reply.remembered = true;
    reply.setLoadedHtml("<p id='details'>ok</p>");
    reply.scroll = 14;
    history.push(std::move(reply));
    history.pushFragment("result#details");
    const auto& anchor = history.current();
    assert(anchor.local && anchor.isPost() && !anchor.html().empty());
    assert(!anchor.remembered && anchor.form.empty());
    assert(history.withinDocument(Command::Back));
    assert(!history.withinDocument(Command::Reload));
    history.commit(Command::Back);
    assert(history.withinDocument(Command::Forward));
    assert(history.current().scroll == 14 && history.current().remembered);
    history.commit(Command::Forward);
    history.push(page("other"));
    assert(!history.withinDocument(Command::Back));
}

static void retentionLimits() {
    NavigationHistory history;
    for (int i = 0; i < 17; ++i) {
        auto entry = page("test");
        entry.scroll = i;
        history.push(std::move(entry));
    }
    while (history.canGoBack())
        history.commit(Command::Back);
    assert(history.current().scroll == 1);
    auto html = Page::fromHtml(P::String(maxHtml, 'x'));
    history.push(std::move(html));
    assert(history.canGoBack() && !history.canGoForward());
    auto reply = Page::fromPost("post");
    reply.setLoadedHtml("x");
    history.push(std::move(reply));
    assert(!history.canGoBack() && history.current().url == "post");
}

static void temporaryHtmlDoesNotEvictPost() {
    NavigationHistory history;
    auto reply = Page::fromPost("https://example.org/save");
    reply.setLoadedHtml("saved");
    reply.releaseTransientHtml();
    history.push(std::move(reply));

    auto article = page("https://example.org/article");
    P::String body(maxHtml, 'x');
    const auto* original = body.data();
    article.setLoadedHtml(std::move(body));
    history.push(std::move(article));
    auto& current = history.current();
    assert(current.html().data() == original);
    assert(current.retainedBytes() == 0 && history.canGoBack());
    current.releaseTransientHtml();
    assert(current.html().empty() && current.html().capacity() < maxHtml);
    history.commit(Command::Back);
    assert(history.current().html() == "saved");
}

static void sourceIsIndependentOfLength() {
    auto blank = Page::fromHtml("");
    assert(blank.isInline() && !blank.isPost() && blank.url == "about:blank");
    auto emptyPost = Page::fromPost("https://example.org/submit");
    emptyPost.setLoadedHtml("");
    assert(emptyPost.isPost() && !emptyPost.isInline());
    auto inlinePage = Page::fromHtml("<h1>Hi</h1>");
    inlinePage.releaseTransientHtml();
    auto anchor = inlinePage.atFragment("about:blank#intro");
    assert(anchor.isInline() && anchor.html() == "<h1>Hi</h1>");
    assert(!anchor.isRemote() && anchor.fragment() == "intro");
    assert(emptyPost.isRemote() && emptyPost.fragment().empty());
    auto file = page("index.html");
    file.setLoadedHtml("temporary");
    assert(file.atFragment("index.html#intro").html().empty());
    file.releaseTransientHtml();
    assert(file.html().empty());
}

static void restoredPageOnBle() {
    auto entry = Page::fromPost("https://example.org/Page");
    entry.setLoadedHtml(R"(<p>Hello</p><IMG SRC="Logo.PNG"><img sRc="Other.png" loading="eager">)");
    ResourceLoader loader(false, false, "en");
    assert(loader.start(entry, nullptr));
    // With no BLE peer the eager request fails. The first image should never be requested here.
    assert(loader.poll() == ResourceLoader::Result::Ready);
    const auto images = loader.takeResources();
    assert(images.size() == 2);
    assert(images[0].url == "https://example.org/Logo.PNG");
    assert(images[0].deferred && !images[0].failure);
    assert(!images[1].deferred && images[1].failure);
}

int main() {
    restoredPageOnBle();
    cancelledThenBranched();
    fragmentOfPostResponse();
    retentionLimits();
    temporaryHtmlDoesNotEvictPost();
    sourceIsIndependentOfLength();
    std::puts("Navigation history OK");
}
