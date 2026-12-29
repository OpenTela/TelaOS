cmake_minimum_required(VERSION 3.16)

string(RANDOM LENGTH 12 ALPHABET "0123456789abcdef" run_id)
set(root "${TEST_ROOT}/${run_id}")
set(dir "${root}/Мои страницы")
file(MAKE_DIRECTORY "${dir}/images")
if(NOT NATIVE_RUNTIME)
  set(memory_options --dram-kb 1024)
endif()

function(check_document output path scenario)
  execute_process(
    COMMAND "${SIMULATOR}" --headless --ephemeral --open "${path}" --screen 480x480
      --run "wait 500; ${scenario}; shot page" --out "${root}/${output}" ${ARGN}
    RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE err TIMEOUT 15
  )
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "${output} (${status})\n${log}\n${err}")
  endif()
endfunction()

check_document(sample "${CMAKE_CURRENT_LIST_DIR}/standalone.html"
  "expect @heading \"К гранитным скалам\"; expect @heading :w 432")

file(WRITE "${dir}/quotes.bax" [=[
<app title="Quotes"><ui default="/main"><page data-rule='5 > 3' id="main">
<label data-info="a > b" id="result">OK</label>
<button title='2 > 1' id="btn">Next</button>
<p id="text"><span title='x > y'>Good</span></p>
</page></ui></app>
]=])
check_document(bax_quotes "${dir}/quotes.bax" "expect @result OK; expect @btn Next; expect @text Good")
file(WRITE "${dir}/templates.bax" [=[
<app title="Test">
  <templates><template id="Item"><label data-note="</template>" id="{key}">{text}</label></template></templates>
  <ui default="/main"><page id="main"><!-- <Item key="bad"/> -->
    <Item key="real" data-extra="a > b" text="OK"/>
    <label id="after">{suffix}</label>
  </page></ui>
  <state><string name="suffix" default="Done"/></state>
</app>
]=])
check_document(bax_templates "${dir}/templates.bax" "expect @real OK; expect @after Done")
file(WRITE "${dir}/quotes.html" [=[
<body><p title="5 > 3" id="result">OK</p><p id="text"><span title='x > y'>Good</span></p>
<div><span title="a > b </div>">Before</span><p id="inside">Still inside</p></div></body>
]=])
check_document(html_quotes "${dir}/quotes.html" "expect @result OK; expect @text Good; expect @inside \"Still inside\"")

file(WRITE "${dir}/entities.html" [=[
<p id="named">&CounterClockwiseContourIntegral;&NotEqualTilde;&fjlig;</p>
<input id="encoded" value="&copy=1&amp;&reg;">
<textarea id="paired">&#x1F50D;&rarr;</textarea>
]=])
check_document(entities "${dir}/entities.html"
  "expect @named \"∳≂̸fj\"; expect @encoded \"&copy=1&®\"; expect @paired \"🔍→\"")

file(WRITE "${dir}/percent.html" [=[
<body style="margin:0">
<div style="padding:5px"><div id="auto" style="min-height:100%;margin-bottom:10px">
<div style="height:25px"></div></div></div>
<div style="height:100px"><div id="fixed" style="min-height:50%">OK</div></div>
</body>
]=])
check_document(percent "${dir}/percent.html" "expect @auto :h 25; expect @fixed :h 50")

file(WRITE "${dir}/padding.html" [=[
<body style="margin:0"><div style="width:400px"><div style="width:50%">
<div id="padded" style="padding:1px 3% 0"><div id="inside" style="height:15px"></div></div>
</div></div></body>
]=])
check_document(padding "${dir}/padding.html" "expect @inside :w 188; expect @padded :h 16")

file(WRITE "${dir}/leading.html" [=[
<html style="padding:0 10%;padding-left:5%"><body style="margin:0;font:16px/1.5 sans-serif">
<div></div><p id="first">First</p>
<p id="later" style="line-height:20px;font:16px / 2 sans-serif">Second</p>
<p id="last" style="font:16px/2 sans-serif;line-height:25px">Third</p></body></html>
]=])
check_document(leading "${dir}/leading.html"
  "expect @first :w 408; expect @first :y 0; expect @first :h 24; expect @later :h 32; expect @last :h 25")
file(WRITE "${dir}/standard.html" "<!DOCTYPE html><body style='margin:0;padding:1px'><p id='p'>Standard</p></body>")
check_document(standard "${dir}/standard.html" "expect @p :y 16")
file(WRITE "${dir}/explicit.html" "<body style='margin:0;padding:1px'><p id='p' style='margin-top:7px'>Custom</p></body>")
check_document(explicit "${dir}/explicit.html" "expect @p :y 7")

file(WRITE "${dir}/empty-block.html" [=[
<body style="margin:0"><button id="regular">Go</button>
<div><p></p><p>  </p><div id="next" style="height:10px"></div></div>
<p style="margin:0"></p><div id="zero" style="height:10px"></div></body>
]=])
check_document(empty-block "${dir}/empty-block.html"
  "expect @next :y 16; expect @zero :y 47")
file(WRITE "${dir}/block-spacing.html" [=[
<!doctype html><style>
:root { --step: 8px }
body { margin:0; line-height:20px }
.note { margin-bottom:19px }
.note p { display:inline }
.separator { height:2px; margin:calc(var(--step) * 3) 0 }
</style>
<div id="note" class="note"><p>Tip</p> <p>Two <em>short</em> runs</p></div>
<div id="rule" class="separator"></div>
<p id="after" style="margin:16px 0">After</p>
]=])
check_document(block-spacing "${dir}/block-spacing.html"
  "expect @note :h 20; expect @rule :y 44; expect @after :y 70")

file(WRITE "${dir}/table-break.html" [=[
<body style="margin:0;line-height:24px"><table id="table" style="border-spacing:0">
<tr><td><span>A<br>B</span></td><br><td><div id="cell">X</div></td></tr></table>
<table style="line-height:30px"><tr><td><div id="custom">X</div></td></tr></table></body>
]=])
check_document(table-break "${dir}/table-break.html"
  "expect @table :y 24; expect @cell :h 18; expect @custom :h 30")

file(WRITE "${dir}/fractional.html" [=[
<body style="margin:0;font:16px/1.2 sans-serif"><table id="fractional" style="border-spacing:0">
<tr><td style="padding:0"><p style="margin:0;line-height:1.4em">A</p></td><br></tr>
<tr id="nextrow"><td style="padding:0">B</td></tr></table></body>
]=])
check_document(fractional "${dir}/fractional.html"
  "expect @fractional :y 19; expect @nextrow :y 23")

file(WRITE "${dir}/precision.html" [=[
<!doctype html><style>body{margin:0;font-family:serif} p{margin:0;line-height:20.8px}</style>
<body><p>A<br>B<br>C<br>D</p><p id="after">After</p>
<p style="width:68px;font:16px/18px monospace" id="wrap"><a href="#a">Текст</a> <a href="#b">я</a></p></body>
]=])
check_document(precision "${dir}/precision.html"
  "expect @after :y 83; expect @wrap :h 18")

# "A test" fits, "A test," does not. The comma stays with the link,
# leaving X on a third line even when the link has multiple styles.
file(WRITE "${dir}/joined.html" [=[
<!doctype html><style>body{width:90%;margin:auto;padding:12px;border:1px solid}
p{margin:0;width:59px;font:16px/18px monospace}</style><body>
<div id="measure"></div><p id="joined">A <a href="#x">te<b>st</b></a>, <a href="#y">X</a></p></body>
]=])
check_document(joined "${dir}/joined.html" "expect @measure :w 432; expect @joined :h 54")

file(WRITE "${dir}/nested.html" [=[
<body style="margin:0"><div><div id="empty"><a style="position:absolute;left:-600px">Skip</a></div>
<div><h1 id="heading">Heading</h1></div></div>
<div id="small" style="font-size:12px">Small</div>
<div id="exact" style="font-size:12px;line-height:13px">Exact</div></body>
]=])
check_document(nested "${dir}/nested.html"
  "expect @empty :h 0; expect @heading :y 0; expect @small :h 15; expect @exact :h 13")

file(WRITE "${dir}/margin-width.html" [=[
<!doctype html><style>
body { margin: 0 25% }
#wide, h5. h6 { font-size: 32px }
#wide { margin: 0 0 0 -20%; font-family: sans-serif }
#small { font: 13px/1 monospace; margin: 0 10%; margin-right: 0 }
</style><body><p id="wide">One line</p><p id="small">Small</p></body>
]=])
check_document(margin_width "${dir}/margin-width.html"
  "expect @wide :x -48; expect @wide :w 288; expect @wide :h 18; expect @small :x 24; expect @small :w 216; expect @small :h 13")

file(WRITE "${dir}/center.html" [=[
<body style="margin:0"><hr id="rule" style="width:118px">
<p id="half" style="width:50%;margin:0 auto">Centered</p>
<p id="right" style="width:80px;margin-left:auto">Right</p></body>
]=])
check_document(center "${dir}/center.html"
  "expect @rule :x 179..181; expect @half :w 240; expect @half :x 120; expect @right :x 400")

configure_file("${CMAKE_CURRENT_LIST_DIR}/../../data/apps/calculator/icon.png" "${dir}/images/Icon.png" COPYONLY)
file(WRITE "${dir}/line-boxes.html" [=[
<!doctype html><style>
body { margin:0; font-family:"Segoe UI",sans-serif }
p { margin:0; font-size:26px }
#fixed { line-height:39px }
#other { font-family:serif; font-size:16px }
#serif { font:32px serif }
</style>
<p id="normal">Normal</p><p id="fixed">Fixed</p><p id="other">Serif</p><p id="serif">Title</p>
]=])
set(lines "expect @normal :h 35; expect @fixed :h 39; expect @other :y 74; expect @other :h 18; expect @serif :h 37")
check_document(line-boxes "${dir}/line-boxes.html" "${lines}")
check_document(line-boxes-desktop "${dir}/line-boxes.html" "${lines}" --desktop-scale 100 ${memory_options})
file(WRITE "${dir}/link-lines.html" [=[
<!doctype html><style>
body { margin:0; line-height:24px }
a { padding:8px; background:#ffa500 }
.box { display:inline-block }
</style>
<div id="links"><a href="#x">One</a> <a href="#y">Two</a></div>
<div id="boxes"><a class="box" href="#z">Three</a></div>
]=])
check_document(link-lines "${dir}/link-lines.html" "expect @links :h 24; expect @boxes :h 34..42")
# An unclosed list ends at its enclosing block. Its items keep their list
# padding and numbering, and the next paragraph stays outside that block.
file(WRITE "${dir}/open-list.html" [=[
<body style="margin:0"><div id="wrap"><ol start="4" id="list" style="margin:0">
<li id="one">Item one<li id="two">Item two</div><p style="margin:0" id="after">Outside</p>
</body>
]=])
check_document(open-list "${dir}/open-list.html"
  "expect @one :w 440; expect @two :w 440; expect @list :h 36; expect @after :x 0; expect @after :y 36")

# Percentage widths are shared across the row. Explicit CSS takes
# precedence over the HTML attribute and an empty gutter keeps its share.
file(WRITE "${dir}/column-width.html" [=[
<style>table{width:400px;border-spacing:0}td{padding:0}</style>
<table><tr><td id="first" width="45%">Short</td><td id="gap" style="width:4%"></td>
<td id="last" width="45%"><a href="#x">Longer</a> paragraph <a href="#y">with</a>
many words and several links.</td></tr></table>
<table><tr><td id="override" width="45%" style="width:25%">Cell</td><td>Other</td></tr></table>
]=])
check_document(column-width "${dir}/column-width.html"
  "expect @first :w 191..192; expect @last :w 191..192; expect @gap :w 17..18; expect @override :w 100")

# At 13px the space in Liberation Sans is about 3.61px. Eight words
# fit in 200px only when the fractional gaps travel with the advances.
file(WRITE "${dir}/inline-metrics.html" [=[
<body style="margin:0"><div id="line" style="font:13px/19px 'Liberation Sans';width:200px">
<a href="#a">one one one one</a> <a href="#b">one one one one</a></div>
<p id="big" style="line-height:19px;margin:0"><b style="font-size:19px">Title</b></p>
<div id="after" style="height:1px"></div>
<div id="form" style="display:flex"><input type="submit" value="Go" style="height:100%"></div>
</body>
]=])
check_document(inline-metrics "${dir}/inline-metrics.html"
  "expect @line :h 19; expect @big :h 19; expect @after :y 38; expect @form :h 21")

file(WRITE "${dir}/float-content.html" [=[
<body style="margin:0"><div style="width:260px">
<div id="side" style="float:right; margin:4px; padding:2px; border:1px solid red">
<div style="width:100px;height:40px"></div></div>
<p id="aside" style="margin:0"><a href="#x" id="word">Read</a> the first part
<a href="#y">here</a> and read the rest below the sidebar. One more line to fill the paragraph.</p>
<div id="end" style="height:5px"></div></div>
</body>
]=])
check_document(float-content "${dir}/float-content.html"
  "expect @side :x 150; expect @side :y 4; expect @side :w 106; expect @aside :y 0; expect @end :y 54..150")
file(WRITE "${dir}/float-text.html" [=[
<body style="margin:0;line-height:20px"><div style="width:220px">
<div id="side" style="float:right; width:138px; margin:4px 4px 4px 10%">
<div style="height:52px"></div></div>
<p id="text" style="margin:0">Three Three Three Three Three</p>
<div id="end" style="height:5px"></div></div></body>
]=])
check_document(float-text "${dir}/float-text.html"
  "expect @side :x 78; expect @side :y 4; expect @text :y 0; expect @text :h 80; expect @end :y 80")
# An unbreakable word and a block after a short paragraph must clear the float.
file(WRITE "${dir}/float-clear.html" [=[
<body style="margin:0;line-height:20px"><div style="width:220px">
<div style="float:right; margin:4px"><div style="width:156px;height:52px"></div></div>
<p id="long" style="margin:0">One unbreakable</p>
<div style="float:right; margin:4px"><div style="width:156px;height:52px"></div></div>
<p id="short" style="margin:0">One</p><div id="end" style="height:5px"></div></div></body>
]=])
check_document(float-clear "${dir}/float-clear.html"
  "expect @long :y 0; expect @long :h 80; expect @short :y 80; expect @short :h 20; expect @end :y 140")

if(JAVASCRIPT)
  # Recompute the early breaks and clearance when the same paragraph
  # gains space and then shrinks again, without rebuilding the document.
  file(WRITE "${dir}/float-resize.html" [=[
<body style="margin:0;line-height:20px">
<div id="wrap" style="width:220px">
<div id="side" style="float:right; margin:4px">
<div style="width:156px;height:52px"></div></div>
<p id="text" style="margin:0">One unbreakable</p>
<div id="end" style="height:5px"></div></div>
<button id="wide" onclick="document.getElementById('wrap').style.width='400px'">Widen</button>
<button id="narrow" onclick="document.getElementById('wrap').style.width='220px'">Narrow</button>
</body>
]=])
  check_document(float-resize "${dir}/float-resize.html" [=[
expect @side :x 60; expect @text :h 80
tap @wide; wait 250; expect @wrap :w 400; expect @side :x 240
expect @text :h 20; expect @end :y 60
tap @narrow; wait 250; expect @wrap :w 220; expect @side :x 60
expect @text :h 80; expect @end :y 80
]=])
endif()

file(WRITE "${dir}/float-nav.html" [=[
<!doctype html><style>
body { margin: 0; line-height: 20px }
.nav { float: left; margin-top: 7px }
ul { margin: 16px 0; padding: 0 }
li { float: left; display: inline; margin: 0 }
</style><div class="nav" id="nav"><ul><li>One</li><li>Two</li></ul></div>
]=])
check_document(float-nav "${dir}/float-nav.html" "expect @nav :h 36")
file(WRITE "${dir}/intrinsic.html" [=[
<!doctype html><style>
body { margin:0; font-family:Verdana,sans-serif }
h3 { margin:0 }
#fixed { line-height:30px }
ul { padding:0; margin:0; text-align:right }
li { float:left; display:inline }
ul li a { margin-left:12px; padding:2px }
</style>
<h3 id="title">Title</h3><h3 id="fixed">Fixed</h3>
<ul><li id="first"><a href="#x">I</a></li></ul>
]=])
set(intrinsic "expect @title :h 23; expect @fixed :h 30; expect @first :w 19..24")
check_document(intrinsic "${dir}/intrinsic.html" "${intrinsic}")
check_document(intrinsic-desktop "${dir}/intrinsic.html" "${intrinsic}" --desktop-scale 100 ${memory_options})
file(WRITE "${dir}/wrap-basis.html" [=[
<!doctype html><style>
body { margin:0 }
.row { display:flex; flex-flow:row wrap; width:400px }
.row > div { height:32px; width:50%; flex:1 }
@media only screen and (max-width:768px) {
    #first { flex-basis:100% }
    #second { flex:1 1 100% }
}
#pair { flex-wrap:nowrap }
#pair > div { flex:1 1 100% }
</style>
<div class="row"><div id="first"></div><div id="second"></div></div>
<div class="row" id="pair"><div id="third"></div><div id="fourth"></div></div>
]=])
check_document(wrap-basis "${dir}/wrap-basis.html"
  "expect @first :w 400; expect @second :w 400; expect @second :y 32; expect @third :w 200; expect @fourth :x 200")

file(WRITE "${dir}/flex-controls.html" [=[
<!doctype html><style>
body { margin:0 }
nav { display:flex; flex-wrap:wrap; width:300px; justify-content:space-between; align-items:center }
</style><nav id="menu"><img id="iconA" width="20" height="20" src="images/Icon.png"><img
  id="iconB" width="40" height="40" src="images/Icon.png"></nav>
]=])
check_document(flex-controls "${dir}/flex-controls.html"
  "expect @menu :h 40; expect @iconA :x 0; expect @iconA :y 10; expect @iconB :x 260; expect @iconB :y 0")

file(WRITE "${dir}/fractional-em.html" [=[
<!doctype html><style>
body { margin:0; font:1.156em/1.3 sans-serif }
#relative { width:10em; height:5.55em }
#percent { font-size:125%; width:10em }
#reset { font-size:18px; width:10em }
#calc { font-size:calc(100% - 1px); width:10em }
</style>
<div id="relative"></div><div id="percent"></div><div id="reset"></div><div id="calc"></div>
]=])
set(em_sizes "expect @relative :w 185; expect @relative :h 103; expect @percent :w 231; expect @reset :w 180; expect @calc :w 175")
check_document(fractional-em "${dir}/fractional-em.html" "${em_sizes}")
check_document(fractional-em-desktop "${dir}/fractional-em.html" "${em_sizes}" --desktop-scale 100 ${memory_options})
file(WRITE "${dir}/middle.html" [=[
<!doctype html><style>
body { margin:0 }
img,strong { vertical-align: middle }
strong { font-size: 32px }
</style>
<div id="row"><img id="icon" src="images/Icon.png" width="44" height="44"><strong>Title</strong></div>
]=])
check_document(middle "${dir}/middle.html" "expect @row :h 44; expect @icon :y 0")
file(WRITE "${dir}/theme.css" "#external { display: none; }")
file(WRITE "${root}/outside.css" "#safe { display: none; }")
file(WRITE "${dir}/Проба.HTML" [=[
<!DOCTYPE html>
<HTML><HEAD><TITLE>Metadata</TITLE>
<LINK REL=stylesheet HREF="./theme.css?v=1">
<link rel="stylesheet" href="../outside.css">
<style>#inline { display: none; }</style>
<script type="text/lua">error('not Lua')</script></HEAD>
<BODY><H1 ID=title>HTML &amp; CSS</H1>
<p id=external>External</p><p id=inline>Inline</p><p id=safe>{literal}</p>
<img id="icon" src="images/Icon.png#test" alt="missing">
<input id=field value="Hello"></BODY></HTML>
]=])
check_document(board "${dir}/Проба.HTML"
  "expect @title \"HTML & CSS\"; expect @external :hidden; expect @inline :hidden; expect @safe :visible; expect @safe \"{literal}\"; expect @icon :w 64; expect @field \"Hello\"")

file(WRITE "${dir}/fragment.HtM" "<title>Hidden</title><p id='text'>Привет</p>")
check_document(desktop "${dir}/fragment.HtM" "expect @text \"Привет\"" --desktop-scale 150 ${memory_options})

set(counter "${CMAKE_CURRENT_LIST_DIR}/counter.html")
# The firmware path: no host preview. A BAX with an adjacent HTML file must
# still run Lua. Both languages then take turns on the very same device.
set(apps "${root}/flash/apps")
file(MAKE_DIRECTORY "${apps}/counterjs" "${apps}/capability")
configure_file("${counter}" "${apps}/counterjs/index.html" COPYONLY)
configure_file("${counter}" "${apps}/capability/index.html" COPYONLY)
file(WRITE "${apps}/capability/capability.bax" [=[
<app title="Lua"><ui default="/main"><page id="main">
  <p id="cap">pending</p>
  <button id="open" onclick="showCounter">Open</button>
</page></ui>
<script>
document.getElementById("cap").textContent = "Lua " .. tostring(app.supportsJavaScript)
function showCounter() app.launch("counterjs") end
</script>
</app>
]=])
if(JAVASCRIPT)
  set(cap "Lua true")
  set(clicks 1)
else()
  set(cap "Lua false")
  set(clicks 0)
endif()
file(WRITE "${root}/launch.sim" "wait 500
> app launch capability
wait 500
expect @cap \"${cap}\"
tap @open
wait 500
tap @plus
expect @count ${clicks}
tree html1
> app launch capability
wait 500
expect @cap \"${cap}\"
tree lua
> app launch counterjs
wait 500
expect @count 0
tap @plus
expect @count ${clicks}
tree html2
")
execute_process(
  COMMAND "${SIMULATOR}" --headless --ephemeral --extra-data "${root}/flash"
    --script "${root}/launch.sim" --out "${root}/installed"
  RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE err TIMEOUT 15
)
if(NOT status STREQUAL "0")
  message(FATAL_ERROR "LittleFS HTML launch (${status})\n${log}\n${err}")
endif()

if(JAVASCRIPT AND NOT NATIVE_RUNTIME)
  if(NOT PYTHON)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(PYTHON "${Python3_EXECUTABLE}")
  endif()
  execute_process(
    COMMAND "${PYTHON}" "${CMAKE_CURRENT_LIST_DIR}/../tools/check_js_memory.py" "${root}/installed"
    RESULT_VARIABLE status
  )
  if(NOT status STREQUAL "0")
    message(FATAL_ERROR "JS memory accounting failed")
  endif()
endif()

if(NOT JAVASCRIPT)
  check_document(static "${counter}" "expect @status \"JavaScript отключён\"; tap @plus; expect @count 0")
  return()
endif()
check_document(counter "${counter}" [=[
expect @status "JavaScript работает"
tap @plus; tap @plus; expect @count 2; tap @reset; expect @count 0
> app launch dom_tags
wait 800; scroll @btn; tap @btn; wait 200
expect @btn Tapped; expect @readTap "read: BUTTON tap"]=]
  --extra-data "${CMAKE_CURRENT_LIST_DIR}/fixtures")
file(WRITE "${dir}/local.js" "order += 'B';")
file(WRITE "${root}/outside.js" "order += 'outside';")
file(WRITE "${dir}/events.htm" [=[
<!doctype html>
<script>let order = 'A';</script>
<SCRIPT SRC="local.js?v=3">order += 'ignored';</SCRIPT>
<script src="../outside.js"></script>
<script type="application/json">order += 'json';</script>
<script language="lua">order += 'lua';</script>
<script type="module">order += 'module';</script>
<template><script>order += 'template';</script></template>
<noscript><script>order += 'noscript';</script></noscript>
<p id="result">initial</p>
<button id="test">Click</button>
<script type="text/javascript">
  const result = document.getElementById('result');
  document.addEventListener('DOMContentLoaded', () => {
    result.textContent = order + 'C';
    const button = document.querySelectorAll('button')[0];
    button.addEventListener('click', event => {
      if (event.currentTarget !== button) throw Error('unstable element');
      result.classList.add('done');
      result.style.color = 'red';
      result.setAttribute('data-ok', 'yes');
      if (result.getAttribute('data-ok') === 'yes' && result.classList.contains('done'))
        result.textContent += 'D';
    }, {once: true});
  });
</script>
]=])
check_document(events "${dir}/events.htm" "expect @result ABC; tap @test; tap @test; expect @result ABCD")

file(WRITE "${dir}/inline.html" [=[
<input id="field" value="hello" oninput="this.value = 'recursive'">
<button id="submit" onclick="const field = document.getElementById('field'); field.value += '!'; this.textContent = field.value">Click</button>
]=])
check_document(inline "${dir}/inline.html" "tap @submit; expect @submit hello!")

file(WRITE "${dir}/interrupt.html" [=[
<p id="result">initial</p>
<script>throw Error('test');</script>
<script>while (true) {}</script>
<script>document.getElementById('result').textContent = 'recovered';</script>
]=])
check_document(interrupt "${dir}/interrupt.html" "expect @result recovered")

file(WRITE "${dir}/memory.html" [=[
<p id="result">initial</p>
<script>
  // QuickJS can abort this entire evaluation on OOM, bypassing catch.
  document.getElementById('result').textContent = 'started';
  new Uint8Array(2 * 1024 * 1024);
  document.getElementById('result').textContent = 'unbounded';
</script>
<script>document.getElementById('result').textContent += '-alive';</script>
]=])
check_document(memory "${dir}/memory.html" "expect @result started-alive")

file(WRITE "${dir}/tree.html" [=[
<html><body><div id="box"></div><p id="result">start</p>
<script>
const box = document.getElementById('box'), result = document.getElementById('result');
const a = document.createElement('button'), b = document.createElement('button');
a.id = 'created';
a.textContent = 'test';
a.style.cssText = 'color:red';
a.onclick = e => { result.textContent += 'A'; };
box.appendChild(b);
box.insertBefore(a, b);
if (box.children[0] === a && a.nextSibling === b && a.parentNode === box)
  result.textContent = 'ok';
b.remove();
try { box.appendChild(box); } catch (e) { result.textContent += 'C'; }
box.removeChild(a);
box.appendChild(a);
box.onclick = e => { result.textContent += 'B'; };
document.addEventListener('click', () => result.textContent += 'D');
</script></body></html>
]=])
check_document(tree "${dir}/tree.html" "expect @result okC; tap @created; expect @result okCABD")

file(WRITE "${dir}/async.html" [=[
<p id="result">start</p><script>
const out = document.getElementById('result');
const skip = () => out.textContent = 'wrong';
clearTimeout(setTimeout(skip, 1));
cancelAnimationFrame(requestAnimationFrame(skip));
queueMicrotask(() => out.textContent = 'micro');
let count = 0;
const interval = setInterval(async () => {
    if (++count < 2) return;
    clearInterval(interval);
    out.textContent += await Promise.resolve('task');
    setTimeout(s => requestAnimationFrame(t => {
        if (t <= performance.now()) out.textContent += s;
    }), 10, 'frame');
}, 20);
</script>
]=])
check_document(async "${dir}/async.html" "wait 500; expect @result microtaskframe")

file(WRITE "${dir}/fragments.html" [=[
<body><p id="a">A</p><p id="d">D</p><script>
const body = document.body, first = body.firstChild;
first.insertAdjacentHTML('afterend', '<p id="b" lang="fr">B</p><p id="c" lang="en">C</p>');
first.insertAdjacentHTML('beforebegin', '<p id="start">Start</p>');
body.insertAdjacentHTML('beforeend', '<p id="end">End</p>');
body.insertAdjacentHTML('afterbegin', '<p id="before">Before</p>');
const order = body.children.map(node => node.id).join('-');
const chosen = body.querySelectorAll('p').find(node => node.lang === navigator.language);
body.prepend(chosen);
if (first === document.getElementById('a') && chosen === body.firstChild)
    first.textContent = order;
</script></body>
]=])
check_document(fragments "${dir}/fragments.html"
  "expect @a before-start-a-b-c-d-end; expect @b B; expect @c C; expect @start Start; expect @before Before")
