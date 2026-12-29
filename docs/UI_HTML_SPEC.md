# UI HTML Specification v0.33

Декларативный язык разметки для создания интерфейсов на ESP32 с LVGL.

## Changelog

- **v0.33** — [WebView](#webview) сообщает направление прокрутки, поддерживает
  изменение высоты и масштаба из Lua. Добавлен обработчик `onfocus` у поля BAX.

- **v0.32** — Выделение текста при входе в поле BAX и закрытие клавиатуры через `ui.blur()`.

- **v0.31** — Координаты нажатия на изображении BAX и цвета холста в Lua.
- **v0.30** — Описаны калибровка подсветки, повторная загрузка страницы в Web,
  правила поиска атрибутов и загрузка изображений через BLE.

- **v0.29** — Добавлены системные настройки экрана, даты и времени и сведения об устройстве.

- **v0.28** — В шторке можно выбрать время до сна. Описано, когда меняется яркость.

- **v0.27** — Добавлены команды буфера обмена, управление подсветкой и автосном из шторки.

- **v0.26** — Описано, какой HTML остаётся в истории WebView и какой адрес получает
  приложение, если скрипт при загрузке переходит к якорю.

- **v0.25** — Уточнено, когда WebView меняет позицию в истории и когда пересоздаёт документ.

- **v0.24** — Поиск в странице, история переходов по якорям, формы и чтение больших статей.

- **v0.23** — Отложенная загрузка изображений WebView и освобождение памяти при прокрутке.

- **v0.22** — Порядок загрузки ресурсов WebView и поддержка JPEG.

- **v0.21** — Внешние SVG в HTML-изображениях WebView.

- **v0.20** — События начала загрузки и восстановления WebView при смене режима симулятора.

- **v0.19** — JavaScript для сетевых страниц, доступ к локальной сети и обмен с Lua.

- **v0.18** — Загрузка страниц и ресурсов, возврат к заполненной форме и HTTP для Lua.

- **v0.17** — [WebView](#webview) в приложениях BAX, управление из Lua и сообщения страницы.
- **v0.16** — Проверка доступности JavaScript из Lua, запуск HTML через `app.launch`.
- **v0.15**: `<link rel="stylesheet" href="style.css">` — стили из файла в `resources/`: [CSS.md](CSS.md).
- **v0.14**: `document:createElement()`, `el:appendChild()`, `insertBefore()`, `removeChild()` — дерево из Lua: [DOM.md](DOM.md).
- **v0.13**: `el:addEventListener()` — события из Lua: `click`, `input`, `change`, `focus`, `blur`: [DOM.md](DOM.md).
- **v0.12**: `el.style` — `style=""` из Lua; `style=""` берут и виджеты TelaOS: [DOM.md](DOM.md), [CSS.md](CSS.md).
- **v0.11**: `document:querySelector()` и `querySelectorAll()` — элементы по селекторам CSS: [DOM.md](DOM.md).
- **v0.10**: `el.classList` — классы элемента из Lua; CSS применяется заново: [DOM.md](DOM.md).
- **v0.9**: `document` для Lua — элементы страницы, как в браузере: [DOM.md](DOM.md).
- **v0.8**: Стандартные HTML-элементы (`p`, `h1`–`h6`, `ul`/`ol`/`li`, `a`, `img`, `form`, `details`, `dialog`…), полный список — [HTML_TAGS.md](HTML_TAGS.md). Текст прямо в странице, `<div>`, `<td>`. `<input type=…>` по HTML. Виджеты без `x`/`y`/`align` на странице с HTML встают в поток. `<br>`, `<img>` без `/>`, `<td>`/`<li>`/`<p>` без закрывающего тега. Все 148 имён цветов CSS (`green` теперь `#008000`, как в браузере; ярко-зелёный — `lime`).
- **v0.7**: `oninput` для input. Canvas: `ondraw`, `ontap`, `onhold`. `onclick` с аргументами. `overflow` для label.
- **v0.6**: Namespaces (`ui.*`, `app.*`, `net.*`, `timer.*`). Templates + `@for`. `<table>`/`<tr>`/`<td>`. setTimeout порядок аргументов. CSV/YAML API.
- **v0.5**: z-index (HTML атрибут, CSS, setAttr)
- **v0.4**: Тег `<config>`. Тег `<network/>`
- **v0.3**: focus(), onenter, onblur, биндинг bgcolor/color, setAttr/getAttr
- **v0.2**: canvas, image, ресурсы, иконки на кнопках
- **v0.1**: Начальная версия

## Структура файлов приложения

```
myapp/
├── myapp.bax        # Обязательно: код приложения
├── icon.png         # Опционально: иконка в лаунчере (64x64)
└── resources/       # Опционально: ресурсы
    ├── plus.png
    ├── minus.png
    └── style.css    # <link rel="stylesheet" href="style.css">
```

---

## Ресурсы (иконки, изображения)

### Пути к ресурсам

Относительные пути ищутся в `resources/`:

```html
<!-- Ищет: myapp/resources/plus.png -->
<button icon="plus.png"/>
<image src="icons/gear.png"/>
<!-- Ищет: myapp/resources/style.css; путь с / — от корня файлов часов -->
<link rel="stylesheet" href="style.css"/>
```

### Иконки на кнопках

```html
<button icon="plus.png" iconsize="48" onclick="add"/>
<button icon="save.png" iconsize="24">Сохранить</button>
```

| Атрибут | Описание | Default |
|---------|----------|---------|
| `icon` | Путь к иконке | — |
| `iconsize` | Размер в px | 24 |

**Формат:** PNG рекомендуется (поддержка прозрачности)

---

## Структура .bax файла

```html
<app os="1.0" title="My App" version="1.0" category="game" icon="system:puzzle-game">
  <config>
    <network/>  <!-- опционально: включить BLE -->
  </config>

  <templates>
    <!-- определения шаблонов -->
  </templates>
  
  <ui default="/main">
    <!-- страницы и группы -->
  </ui>
  
  <state>
    <!-- переменные состояния -->
  </state>
  
  <timer interval="1000" call="functionName"/>
  
  <script language="lua">
    -- код скриптов
  </script>
  
  <style>
    /* CSS-подобные стили */
  </style>
</app>
```

### Атрибуты `<app>`

| Атрибут | Описание | Default |
|---------|----------|---------|
| `os` | Минимальная версия TelaOS | — |
| `title` | Название в лаунчере | Имя папки с заглавной |
| `version` | Версия приложения | — |
| `category` | Категория (`game`, `study`, ...) | — |
| `icon` | Иконка (см. ниже) | Авто из `icon.png` или первая буква |

**Иконки (приоритет):**
1. Файл `icon.png` в папке приложения — используется автоматически, атрибут не нужен
2. `icon="system:puzzle-game"` — системная из `/system/resources/icons/puzzle-game.png`
3. Без иконки и без `icon.png` — отображается первая буква title

---

## Навигация

### Standalone страницы

```html
<page id="settings">
  <!-- контент -->
</page>
```

Переход: `href="/settings"` или `ui.navigate("/settings")` из Lua.

### Группы страниц (свайп)

```html
<group id="main" default="home" orientation="horizontal" indicator="dots">
  <page id="home">...</page>
  <page id="stats">...</page>
</group>
```

| Атрибут | Значения | Default | Описание |
|---------|----------|---------|----------|
| `id` | string | required | Идентификатор группы |
| `default` | string | первая | Страница по умолчанию |
| `orientation` | `horizontal`, `vertical`, `h`, `v` | `horizontal` | Направление свайпа |
| `indicator` | `scrollbar`, `dots`, `none` | `scrollbar` | Индикатор |

---

## Выравнивание — Единая система

### Концепция

Два типа выравнивания с симметричным API:

| | Элемент на странице | Текст внутри элемента |
|---|---|---|
| **Полная форма** | `align="h v"` | `text-align="h v"` |
| **Только H** | `align="h"` | `text-align="h"` |
| **Только V** | `valign="v"` | `text-valign="v"` |

**Значения:**
- Горизонталь (h): `left`, `center`, `right`
- Вертикаль (v): `top`, `center`, `bottom`

### Позиция элемента

```html
<!-- Центр экрана -->
<label align="center center">HELLO</label>

<!-- Правый нижний угол -->
<label align="right bottom">Corner</label>

<!-- Только горизонталь + y координата -->
<label align="center" y="10%">Top center</label>

<!-- Раздельные атрибуты -->
<label align="center" valign="bottom">Bottom center</label>
```

**Приоритет:** координаты `x`/`y` > атрибуты `align`/`valign`

### Текст внутри элемента

```html
<!-- Полная форма -->
<label w="200" h="100" text-align="center center">
  Centered text
</label>

<!-- Раздельные атрибуты -->
<label w="200" h="100" text-align="center" text-valign="bottom">
  Bottom center
</label>

<!-- Только вертикаль -->
<label w="200" h="100" text-valign="center">
  Vertically centered
</label>
```

**Важно:** `text-valign` работает только при заданной высоте (`h`).

---

## Виджеты

### webview

Встраивает отдельный документ HTML в страницу BAX. Панель навигации и остальной
интерфейс остаются частью приложения. В [примере «Путеводитель»](../sim/examples/webview/webview.bax)
шапку и кнопки рисует BAX, маршрут — HTML, а кнопка в документе передаёт выбор в Lua.

```html
<app title="Книга">
  <ui default="/main">
    <page id="main">
      <webview id="book" x="0" y="0" w="100%" h="85%" src="index.html"/>
      <button x="0" y="86%" w="45%" h="13%" onclick="back">Назад</button>
    </page>
  </ui>
  <script>
    function back() webview.back("book") end
    webview.on("book", function(event, value)
      if event == "load" then print(webview.info("book").title) end
      if event == "message" then print(value) end
    end)
  </script>
</app>
```

Для приложения `book` положите HTML в `/apps/book/resources/index.html`. В симуляторе
откройте `book.bax` с диска. Папка `resources/` должна лежать рядом с `book.bax`.

| Атрибут | Значение |
|---|---|
| `id` | Уникальное имя для Lua. Имена внутри разных документов могут совпадать. |
| `src` | Путь к файлу HTML или HTM от `resources/`. Ссылки, картинки, CSS и JS внутри страницы отсчитываются от её каталога. Переход выше `resources/` запрещён. |
| `srcdoc` | HTML в атрибуте, например `srcdoc="&lt;p&gt;Привет&lt;/p&gt;"`. При создании имеет приоритет над `src`. |
| `network` | `true` разрешает навигацию по HTTP и HTTPS. По умолчанию внешние ссылки передаются приложению. |
| `javascript` | В сборке с `TELA_SUPPORT_JS` по умолчанию исполняются локальные скрипты. Значение `true` или `1` включает также сетевые, `false` или `0` отключает все. |
| `lang` | Язык для `navigator.language`, по умолчанию `en`. |
| `scroll-events` | При `true` обработчик получает событие `scroll` со значением `down` или `up` при прокрутке документа пальцем или колесом. Переходы по якорям и восстановление истории это событие не вызывают. |
| `local-network` | `true` разрешает сетевым страницам этого окна запросы к частным адресам. Проверка источника ответа сохраняется. |
| `bridge-origin` | Точный источник сетевой страницы, которой разрешён обмен сообщениями с Lua, например `https://example.org`. Путь и завершающий слеш не указываются. |
| `x`, `y`, `w`, `h`, `class`, `style`, `hidden` | Положение и оформление внешнего контейнера. По умолчанию занимает 100% доступной ширины и высоты. |

У каждого документа собственные DOM, таблица стилей, поля, прокрутка, история и окружение
JS. Размеры для `@media`, `vw` и `vh` берутся по внутренней области окна при загрузке.
HTML подчиняется [обычным правилам TelaOS](HTML_TAGS.md#отдельный-документ-html).
Вложенные WebView внутри HTML не создаются.

#### Управление из Lua

Переход выполняется после выхода из обработчика. Команды возвращают `true`, если запрос
принят. До обработки действует последняя принятая команда навигации. Результат загрузки
приходит отдельно. Вызов `webview.on` из основного скрипта успевает принять первую загрузку.

| Вызов | Действие |
|---|---|
| `webview.load(id, path)` | Открыть файл от `resources/` или URL при `network="true"`. Можно также сменить `src` через DOM приложения. |
| `webview.loadHTML(id, html)` | Показать строку с адресом `about:blank`. Относительные пути начинаются в `resources/`. |
| `webview.back(id)`, `webview.forward(id)` | Перейти по истории. На границе вернут `false`. |
| `webview.reload(id)` | Перечитать текущую запись без добавления в историю. |
| `webview.stop(id)` | Отменить ожидающий переход. Уже начатый разбор страницы синхронный. |
| `webview.findText(id, text[, position])` | Возвращает номер выделенного текстового блока и число найденных блоков. Нумерация с 1, переход за границу замыкается по кругу. Пустая строка снимает выделение. |
| `webview.setViewport(id, top, height)` | Переместить окно по вертикали и изменить высоту в пикселях с поправкой на прокрутку. Вернёт `false`, если после расширения не останется места для обратной прокрутки. |
| `webview.setZoom(id, percent)` | Пересчитать размеры и переносы строк в открытом документе. Допустимы целые числа от 75 до 200. Масштаб сохраняется при переходах в этом окне. |
| `webview.info(id)` | Таблица с полями `url`, `title`, `loading`, `canGoBack`, `canGoForward`, `javascript`, `error`, `zoom` (в процентах, изначально 100). Для неизвестного имени возвращается `nil`. Поле `javascript` показывает, запущен ли движок в текущем документе. |
| `webview.on(id, function(event, value) ... end)` | Заменить обработчик событий. Значение `nil` снимает подписку. |
| `webview.postMessage(id, text)` | Передать строку работающему JS. [Обмен сообщениями и навигация](DOM.md#webview). |

При смене масштаба WebView меняет шрифты и размеры в пикселях, заново раскладывает
текст и изображения. Поля формы и контекст JS сохраняются. Повторной отправки формы
нет. Правила `@media` остаются выбранными при загрузке. Содержимое с фиксированной
шириной при увеличении может потребовать горизонтальной прокрутки.

Событие `loadstart` сообщает запрошенный адрес в начале сетевого перехода, в том числе
по ссылке внутри документа. При пересоздании окна после смены режима симулятора
событие `resize` приходит до повторной загрузки. В обработчике можно заново задать
размеры виджетов из Lua. Событие `load` содержит адрес документа после загрузки, `message` — строку из JS, `link` — внешний
адрес HTTP или HTTPS при отключённой сетевой навигации. Ссылка `#id` прокручивает
документ к элементу. Событие `location` сообщает новый адрес. Переход по якорю
и возврат в пределах открытого документа сохраняют прокрутку без повторного запроса.

Поиск по тексту выполняется локально. Он пропускает поля ввода и скрытые элементы.
Несколько совпадений в одном блоке считаются одним результатом. Например,
`local current, total = webview.findText("book", "Байкал", 1)` прокручивает страницу
к первому совпадению. Если совпадений нет, оба числа равны нулю.

После [отправки формы](HTML_TAGS.md#формы) методом POST WebView сохраняет в истории
ответ. Возврат, переход вперёд и обновление показывают этот ответ без повторной отправки.
Внешние ресурсы ответа, например таблицы стилей, WebView запрашивает заново.

С `network="true"` WebView запрашивает страницу асинхронно. Относительные ссылки
разрешаются от конечного URL. Обычная страница может занимать до 256 КиБ. Для сетевого
HTML большего размера, до 1 МиБ, WebView пробует извлечь статью из `main` или `article`.
В режиме чтения остаются заголовки, абзацы, ссылки и строки таблиц с несколькими ячейками.
Нет скриптов, картинок и форм. Бюджет текста составляет 64 КиБ, до 240 блоков и 480 ссылок.
При обрезке статьи по объёму или числу блоков в конце появляется уведомление.
Если подходящей статьи нет, WebView сообщает об ошибке размера.

На CSS, изображения и внешние
скрипты при открытии отведены ещё 256 КиБ и до 24 запросов. Сначала загружаются стили
и разрешённые скрипты, затем изображения. Внутри каждой группы сохраняется
порядок документа. Для ресурсов одного типа повторные ссылки на один и тот же
полный URL без фрагмента `#…` занимают одно место. Редиректы ресурсов отключены. Сетевой документ не загружает файлы
из LittleFS. CSS, PNG, JPEG и [SVG](HTML_TAGS.md#встроенный-svg) требуют совпадения схемы, узла и порта. Для внешних скриптов
с другого источника действуют те же проверки ответа, что для [fetch](DOM.md#javascript-в-html).

Имена атрибутов HTML и BAX сравниваются без учёта регистра латинских букв.
Например, `src`, `SRC` и `sRc` обозначают один атрибут. Значения сохраняют исходный
регистр, включая пути к ресурсам и идентификаторы. При повторе имени читается
первое значение. Это правило действует и при предварительном поиске ресурсов.

WebView запоминает до 96 разных ресурсов страницы. Загрузку картинок с
`loading="lazy"` откладывает до появления в видимой области. После восьми
ресурсов так же обрабатывает картинки с заданной шириной или высотой. При передаче
через BLE загрузка картинок по умолчанию отложена с первого изображения, чтобы можно
было читать текст и переходить по ссылкам. Явное `loading="eager"` сохраняет раннюю
загрузку в пределах бюджета. Картинки за пределом начальной очереди также ждут прокрутки.
Для отложенных файлов действует отдельный лимит 256 КиБ на сохранённые в памяти
ответы. Загрузки идут по одной. Когда картинка уходит с экрана, её виджет внутри
зарезервированной области удаляется. После ухода последней копии освобождаются
и байты файла. При возврате может понадобиться повторный запрос. Событие `load`
страницы не ждёт отложенных картинок. Для устойчивой раскладки задавайте обе стороны.

```html
<webview id="site" network="true" javascript="true" lang="ru" src="https://example.org/"/>
```

В таком окне страница работает со своим DOM без доступа к `window.TelaOS`.
Если приложение само открывает `http://localhost:8000/`, страница сможет загрузить
`/api` с того же порта. То же правило действует для прямого адреса петли обратной
связи и частного IPv4. Для доступа к другим узлам локальной сети включайте
`local-network` только в окне для доверенных страниц. Настройка распространяется
на все последующие переходы в этом окне.

При ошибке загрузки остаётся прежняя страница. `network-unavailable` означает, что
запрос не начался, `http-404` и аналогичные коды передают статус сервера. `http-0`
означает ошибку транспорта, тайм-аут либо превышение лимита ответа.

На плате нужен BLE-мост с поддержкой `webUrl`. Например, запустите
`python tools/ble_assistant.py --daemon` на компьютере с Bluetooth. Если плату уже
занял другой клиент, сначала отключите его. Синхронизация времени сама по себе
не подтверждает поддержку Web. В приложении Web при сетевой ошибке поверх документа
появляется локальная страница с причиной сбоя. Кнопка «Повторить» заново открывает
тот же адрес. У каждой вкладки своё состояние ошибки.

Событие `error` сообщает причину ошибки. При `invalid-path`, `not-html`, `not-found`,
`too-large` или `invalid-html` текущая страница и история сохраняются. Ошибки
`out-of-memory` и `javascript-init` возможны уже во время создания новой страницы.

На приложение приходится до четырёх WebView. В каждом хранится до 16 записей истории.
Размер файла HTML ограничен 256 КиБ. Ещё один лимит в 256 КиБ действует на сумму размеров
встроенного HTML и ответов POST в истории одного WebView. Исходный HTML из файла или ответа
GET освобождается после построения документа и в эту сумму не входит.

При переходе по новой ссылке последующие записи заменяются после успешной загрузки.
[`ResourceLoader`](../src/ui/ui_web_loader.h) загружает страницу и её ресурсы.
Пока загрузка идёт, [`NavigationHistory`](../src/ui/ui_web_history.h) сохраняет
позицию в истории. При отмене или ошибке запроса команды «Назад» и «Вперёд»
по-прежнему ведут на те же страницы. При переходе между якорями WebView меняет
цель и прокрутку. Если скрипт при загрузке страницы переходит к `#target`, событие
`load` передаёт приложению адрес с этим фрагментом. «Назад» возвращает к прежней
позиции в том же документе.

При возврате на другую страницу WebView создаёт документ заново,
восстанавливает прокрутку и значения до 32 полей (до 8 КиБ на страницу, до 4096 байт
на текстовое поле). Поля сопоставляются по типу, `id` или `name` и порядку в документе.
Пароли и поля с `autocomplete="off"` пропускаются. Скрипты запускаются заново. История
живёт в памяти до уничтожения WebView. [Браузер](../data/apps/web/web.bax) отдельно
сохраняет закладки в LittleFS.

### label

```html
<label x="10" y="20" color="#fff">Static text</label>
<label align="center" y="5%" color="#0f0">{variable}</label>
<label x="10%" y="10%" w="80%" h="100" 
       bgcolor="#333" text-align="center center">
  Centered in box
</label>
```

| Атрибут | Описание |
|---------|----------|
| `x`, `y` | Позиция (px или %) |
| `w`, `h` | Размер (px или %) |
| `align` | Позиция элемента: `"h"` или `"h v"` |
| `valign` | Позиция элемента (вертикаль) |
| `text-align` | Текст внутри: `"h"` или `"h v"` |
| `text-valign` | Текст внутри (вертикаль) |
| `color` | Цвет текста (#RRGGBB или `{var}`) |
| `bgcolor` | Цвет фона (#RRGGBB или `{var}`) |
| `font` | Размер: 16, 32, 48, 72 |
| `radius` | Скругление углов (px) |
| `z-index` | Порядок наложения (>0 наверх, <0 назад) |
| `visible` | Видимость (`{var}`) |
| `class` | CSS класс (поддерживает `{var}`) |
| `overflow` | `ellipsis`, `clip`, `scroll` |

### button

```html
<button x="5%" y="70%" w="90%" h="40" bgcolor="#06f" onclick="doSomething">
  Click me
</button>
<button href="/settings">Settings</button>
<button icon="icons/gear.png" w="50" h="50"/>
```

| Атрибут | Описание |
|---------|----------|
| `x`, `y`, `w`, `h` | Позиция и размер |
| `align`, `valign` | Позиция элемента |
| `onclick` | Lua выражение при нажатии |
| `onhold` | Lua функция при удержании |
| `href` | Навигация на страницу |
| `icon` | Путь к иконке |
| `iconsize` | Размер иконки (default: 24) |
| `overflow="ellipsis"` | Обрезать длинную подпись по ширине кнопки с многоточием. Для кнопок BAX с простым текстом без иконки. |
| `bgcolor` | Цвет фона (#RRGGBB или `{var}`) |
| `color` | Цвет текста (#RRGGBB или `{var}`) |
| `radius` | Скругление углов |
| `z-index` | Порядок наложения (>0 наверх, <0 назад) |
| `visible` | Видимость (`{var}`) |
| `class` | CSS класс (поддерживает `{var}`) |

**onclick с аргументами:** если содержит `(`, выполняется как Lua-выражение:
```html
<button onclick="appendDigit('7')">7</button>
<button onclick="doTap(2,3)">Cell</button>
```

### slider

```html
<slider x="5%" y="50%" w="90%" min="0" max="100" bind="brightness"/>
```

| Атрибут | Описание |
|---------|----------|
| `min`, `max` | Диапазон значений |
| `bind` | Привязка к state |
| `onchange` | Lua функция при изменении |
| `z-index` | Порядок наложения |

### switch

```html
<switch x="35%" y="34%" bind="enabled" onchange="onToggle"/>
```

| Атрибут | Описание |
|---------|----------|
| `bind` | Привязка к state ("true"/"false") |
| `onchange` | Lua функция при переключении |
| `z-index` | Порядок наложения |

### input

```html
<input x="5%" y="22%" w="90%" h="35" bind="userName" placeholder="Name"/>
```

| Атрибут | Описание |
|---------|----------|
| `bind` | Привязка к state |
| `placeholder` | Текст-подсказка |
| `password` | Маскировать ввод (true/false) |
| `data-select="all"` | В редактируемом поле BAX выделить текст при первом касании или вызове `focus()`. Повторное касание ставит курсор. Для паролей и HTML-документов опция отключена. |
| `onenter` | Lua функция при Enter |
| `onfocus` | Обработчик Lua при получении фокуса редактируемым полем BAX. |
| `oninput` | Lua функция при каждом нажатии клавиши |
| `onblur` | Lua функция при потере фокуса |
| `z-index` | Порядок наложения |

### canvas

```html
<canvas id="draw" x="0" y="0" w="100%" h="100%"/>
```

**События canvas:**
```html
<canvas id="c" ontap="onTap" onhold="onHold" ondraw="onDraw"/>
```

| Атрибут | Описание | Callback |
|---------|----------|----------|
| `ontap` | Одиночный тап | `function(x, y)` — координаты тапа |
| `onhold` | Удержание | `function(x, y)` — координаты |
| `ondraw` | Рисование (continuous) | вызывается при перемещении |

Рисование из Lua:
```lua
canvas.clear("draw", "#000000")
canvas.rect("draw", 10, 10, 50, 50, "#ff0000")
canvas.pixel("draw", 100, 100, "#00ff00")
canvas.line("draw", 0, 0, 100, 100, "#ffffff")
canvas.circle("draw", 120, 120, 30, "#0000ff")
canvas.refresh("draw")
```

Цвет задаётся строкой `"#RRGGBB"` или целым числом `0xRRGGBB`. Холст
использует ARGB8888 с непрозрачным цветом независимо от глубины цвета экрана.

### image

```html
<image x="10" y="10" src="icons/logo.png"/>
<image x="10" y="10" w="48" h="48" src="icons/icon.png"/>
<image x="0" y="0" w="480" h="480" src="acid.png" ontap="surface"/>
```

В BAX у изображения с заданными `w` и `h` обработчик `function surface(x, y)`
получает координаты относительно верхнего левого угла области на экране.
Начало координат — (0, 0). При изменении размера координаты измеряются
в пикселях этой области. Так одна картинка задаёт раскладку панели
[ACID 480](../experiments/acid480/acid480.bax). Для обычного HTML обработчик
Lua из атрибута `ontap` недоступен.

---

## Table Layout

```html
<table x="0" y="10%" w="100%" h="60%" cellspacing="2%" bgcolor="#000">
  <tr h="12%">
    <td w="20%"><label>Header</label></td>
    <td><button onclick="doSomething">Click</button></td>
  </tr>
</table>
```

| Тег | Атрибуты | Описание |
|-----|----------|----------|
| `<table>` | `x`, `y`, `w`, `h`, `cellspacing`/`gap`, `bgcolor` | Flex-column контейнер |
| `<tr>` | `h`, `visible`, `bgcolor` | Flex-row (строка) |
| `<td>` | `w`, `visible`, `bgcolor` | Flex-cell (ячейка). Без `w` → равные доли |

Дочерние виджеты внутри `<td>` заполняют ячейку целиком. Текст прямо в `<td>` тоже виден;
`<th>`, `<caption>`, `<thead>`/`<tbody>`/`<tfoot>` — как в HTML.

---

## Стандартный HTML

Кроме TelaOS-виджетов, движок понимает стандартные HTML-элементы: блоки идут сверху вниз,
текст переносится, как в браузере. Виджеты с `x`/`y`/`align` остаются на своих местах.

```html
<page id="main">
  <h1>Погода</h1>
  <p>Сегодня <b>+3°</b>, ветер <i>слабый</i>. <a href="/week">На неделю</a></p>
  <ul>
    <li>Утром туман
    <li>Днём солнце
  </ul>
  <details><summary>Подробнее</summary><p>Давление 750 мм</p></details>
</page>
```

Все элементы справочника MDN и что с каждым делает TelaOS — [HTML_TAGS.md](HTML_TAGS.md).

---

## Templates

### Определение

```html
<templates>
  <template id="Num">
    <td><button class="btn" onclick="appendDigit('{n}')">{n}</button></td>
  </template>
</templates>
```

Правила:
- `id` — PascalCase (начинается с заглавной)
- `{param}` подставляются из атрибутов вызова

### Вызов

```html
<Num n="7"/>
```

### Вложенные шаблоны

```html
<template id="Cell">
  <td><button id="{col}{row}" bgcolor="{bg{col}{row}}">{v{col}{row}}</button></td>
</template>

<template id="DataRow">
  <tr>
    <Cell col="A" row="{row}"/>
    <Cell col="B" row="{row}"/>
  </tr>
</template>
```

Multi-pass: `{bg{col}{row}}` → `{bgA1}` → state binding.

---

## @for Directive

```
@for(variable in start..end [step N]) {
  body
}
```

### Примеры

```html
@for(i in 0..9) {
  <button id="b_{i}">{i}</button>
}

@for(r in 1..8) {
  <DataRow row="{r}"/>
}
```

### Вложенные циклы

```html
@for(r in 1..3) {
  <tr>
    @for(c in 0..5) {
      <td><button>R{r}C{c}</button></td>
    }
  </tr>
}
```

### Pipeline обработки

```
Raw HTML → parse_templates() → цикл (max 8 проходов):
  ├── expand @for
  ├── expand <PascalCase/>
  └── если стабильно → стоп
→ Expanded HTML → создание виджетов
```

---

## State (состояние)

```html
<state>
  <string name="userName" default=""/>
  <string name="status" default="Ready"/>
  <int name="count" default="0"/>
  <int name="brightness" default="50"/>
  <bool name="enabled" default="false"/>
  <float name="temperature" default="22.5"/>
</state>
```

**Типы переменных:**
| Тип | Lua | Default |
|-----|-----|---------|
| `string` | `state.name = "text"` | `""` |
| `int` | `state.count = state.count + 1` | `0` |
| `bool` | `state.enabled = true` | `false` |
| `float` | `state.temp = 22.5` | `0.0` |

Доступ из Lua: `state.variableName`

---

## Биндинг

### Текстовый биндинг

```html
<label>{time}</label>           <!-- полная замена -->
<label>Time: {time}</label>     <!-- шаблон -->
```

### Двусторонний биндинг

```html
<slider bind="brightness"/>     <!-- виджет ↔ state -->
<switch bind="enabled"/>
<input bind="userName"/>
```

### Биндинг атрибутов

```html
<button bgcolor="{btnColor}">Dynamic color</button>
<label color="{textColor}" bgcolor="{bgColor}">Styled</label>
<label visible="{isVisible}">Conditional</label>
<label class="{dynamicClass}">Styled</label>
```

---

## События

```html
<button onclick="myFunction">Click</button>
<button onclick="doTap(1,2)">With args</button>
<button onhold="longPress">Hold me</button>
<slider onchange="onValueChange"/>
<switch onchange="onToggle"/>
<input onenter="onSubmit" oninput="onKeystroke" onblur="onLostFocus"/>
<canvas id="c" ondraw="paint" ontap="tap" onhold="hold"/>
```

**onclick с аргументами:** если значение содержит `(`, вызывается `execute()` (полное Lua-выражение), иначе `call()` (имя функции).

---

## Таймеры

```html
<timer interval="1000" call="updateTime"/>
<timer interval="500" call="animate"/>
```

---

## Lua API

```html
<script language="lua">
  function updateTime()
    local h = os.date("%H")
    local m = os.date("%M")
    state.time = h .. ":" .. m
  end
</script>
```

### Namespaces

Все функции доступны через namespace и как глобальные алиасы для обратной совместимости.

#### ui.* — управление интерфейсом

| Функция | Описание |
|---------|----------|
| `ui.navigate("/page")` | Переход на страницу |
| `ui.focus("widgetId")` | Фокус на input |
| `ui.blur("widgetId")` | Закрыть клавиатуру указанного поля, сохранив текст. Обработчик `onenter` не вызывается. Возвращает `false`, если поле не найдено. |
| `ui.setAttr("id", "attr", "value")` | Изменить атрибут |
| `ui.getAttr("id", "attr")` | Получить атрибут |
| `ui.freeze()` | Заморозить обновления UI |
| `ui.unfreeze()` | Разморозить обновления UI |

**Алиасы:** `navigate()`, `focus()`, `setAttr()`, `getAttr()`

**setAttr/getAttr атрибуты:** `bgcolor`, `color`, `text`, `visible`, `x`, `y`, `w`, `h`, `z-index`

#### document — элементы, как в браузере

| Функция | Описание |
|---------|----------|
| `document.getElementById("id")` | Элемент или `nil` |
| `el.textContent` | Текст элемента: чтение и запись |
| `el:getAttribute(name)` / `el:setAttribute(name, value)` / `el:removeAttribute(name)` | Атрибуты; `setAttribute` делает то, что атрибут делает в разметке |
| `el.classList:add(name)` / `remove` / `toggle` / `contains` | Классы; CSS применяется заново |
| `document:querySelector(s)` / `document:querySelectorAll(s)` | Первый элемент по селектору CSS или все — таблицей; у `el:` — внутри элемента |
| `el.style.color = "red"` / `el.style.cssText` | Свойства `style=""`; CSS применяется заново |
| `el:addEventListener("click", fn)` / `el:removeEventListener(type, fn)` | События; `e:preventDefault()`, `e:stopPropagation()` |
| `document:createElement(tag)` / `el:appendChild(c)` / `el:insertBefore(c, ref)` / `el:removeChild(c)` | Дерево: новые элементы строятся, как разметка |

Всё о них — [DOM.md](DOM.md).

#### app.* — управление приложением

| Функция | Описание |
|---------|----------|
| `app.exit([code[, msg]])` | Выйти в launcher |
| `app.launch(name)` | Запустить другое приложение |
| `app.supportsJavaScript` | Логическое значение, показывающее, включён ли JS для [HTML в LittleFS](HTML_TAGS.md#html-в-littlefs) |

**Алиас:** `exit()`

#### timer.* — таймеры из Lua

| Функция | Описание |
|---------|----------|
| `timer.once(callback, ms)` | Однократный таймер |
| `timer.interval(callback, ms)` | Повторяющийся таймер |
| `timer.clear(name)` | Отменить таймер по имени |

`callback` — строка `"funcName"` или function reference.

**Алиас:** `setTimeout(callback, ms)` = `timer.once()`

**⚠️ Порядок аргументов:** callback первый, ms второй.

```lua
timer.once("gameTick", 200)            -- string callback
timer.once(function() doStuff() end, 500) -- function callback
setTimeout("gameTick", 200)            -- alias
```

#### net.* — сеть

| Функция | Описание |
|---------|----------|
| `net.fetch(opts, callback)` | Асинхронный HTTP или HTTPS через libcurl в симуляторе и BLE-мост на устройстве |
| `net.connected()` | Проверка BLE для приложений с авторизацией через мост |
| `net.connected("http")` | Наличие транспорта для HTTP. Доступность конкретного сайта определяет ответ на запрос |

**Алиас:** `fetch()`

Поддерживаются GET и POST, до четырёх одновременных запросов Lua. Параметры
`authorize` и `fields` относятся к BLE-мосту. Симулятор отклоняет запросы, требующие
этих возможностей. Размер ответа ограничен 256 КиБ. При выходе запросы отменяются.

**Опции fetch:**

| Поле | Описание | Default |
|------|----------|---------|
| `url` | URL запроса | required |
| `method` | HTTP метод | `"GET"` |
| `body` | Тело запроса | — |
| `format` | `"json"` — body как Lua таблица | — |
| `authorize` | `true` — bridge подставит API ключи | `false` |
| `fields` | Список полей для выборки из JSON | — |

**Ответ callback(r):**

| Поле | Описание |
|------|----------|
| `r.status` | HTTP код (200, 404...) |
| `r.body` | Тело ответа (string или table) |
| `r.ok` | `true` если status 200-299 |
| `r.error` | Текст ошибки |

**Пример:**
```lua
fetch({
  url = "https://api.example.com/data",
  authorize = true,
  format = "json",
  fields = {"name", "value"}
}, function(r)
  if r.ok then
    state.result = r.body.name
  end
end)
```

#### canvas.* — рисование

| Функция | Описание |
|---------|----------|
| `canvas.clear(id, color)` | Очистить |
| `canvas.rect(id, x, y, w, h, color)` | Прямоугольник |
| `canvas.pixel(id, x, y, color)` | Пиксель |
| `canvas.line(id, x1, y1, x2, y2, color)` | Линия |
| `canvas.circle(id, cx, cy, r, color)` | Круг |
| `canvas.refresh(id)` | Обновить экран |

#### os.* — время

| Функция | Описание |
|---------|----------|
| `os.date(fmt)` | Форматированная дата |
| `os.date("*t")` | Таблица `{year,month,day,hour,min,sec,wday,yday}` |
| `os.time()` | Unix timestamp (секунды) |
| `os.time({year,month,day,...})` | Timestamp из таблицы |

**Счётчик без RTC:** локальная переменная + таймер:
```lua
local sec = 0
function tick()
  sec = sec + 1
  state.time = string.format("%02d:%02d", sec / 60, sec % 60)
end
```

#### json.* — JSON

| Функция | Описание |
|---------|----------|
| `json.parse(s)` / `json.decode(s)` | JSON string → Lua table |
| `json.stringify(t)` / `json.encode(t)` | Lua table → JSON string |

#### CSV.* — работа с CSV

| Функция | Описание |
|---------|----------|
| `CSV.load(filename)` | Загрузить из файла |
| `CSV.loadText(text)` | Парсить из строки |
| `csv:records(count?)` | Получить записи как dict'ы |
| `csv:rows(count?)` | Получить записи как массивы |
| `csv:add(record)` | Добавить запись |
| `csv:save(onlyNew?)` | Сохранить в файл |

#### YAML.* — работа с YAML

| Функция | Описание |
|---------|----------|
| `YAML.load(filename)` | Загрузить из файла |
| `YAML.loadText(text)` | Парсить из строки |
| `yaml:get("a.b.c")` | Получить значение |
| `yaml:set("a.b.c", v)` | Установить значение |
| `yaml:tree()` | Lua table (reference) |
| `yaml:save(filename?)` | Сохранить в файл |

#### Прочее

| Функция | Описание |
|---------|----------|
| `print(...)` | Вывод в консоль |
| `state.varName` | Чтение/запись переменных |

---

## Стили (CSS-like)

```html
<style>
  button { bgcolor: #333; radius: 8; }
  button.primary { bgcolor: #0066ff; }
  label.title { font: 48; color: #fff; }
  label.overlay { z-index: 1; }
</style>

<button class="primary">OK</button>
<label class="title">Hello</label>
```

**Поддерживаемые CSS свойства:**

| CSS | Описание |
|-----|----------|
| `color` | Цвет текста |
| `bgcolor` / `background` / `background-color` | Цвет фона |
| `font` / `font-size` | Размер шрифта |
| `radius` / `border-radius` | Скругление |
| `z-index` | Порядок наложения |
| `width`, `height` | Размер |
| `left`, `top` | Позиция |
| `padding` | Отступ (+ `-left`, `-right`, `-top`, `-bottom`) |
| `opacity` | Прозрачность |
| `text-align` | Выравнивание текста |

**Селекторы:**
- `button` — тег
- `.primary` — класс
- `button.primary` — compound (тег + класс)
- `.a, .b` — группировка

**Специфичность:** tag(1) < class(10) < tag.class(11) < tag.class1.class2(21)

**Динамический класс:** `class="{var}"` — CSS пересчитывается при изменении state.

---

## Полный пример

```html
<app>
  <ui default="/main">
    <group id="main" default="home" orientation="horizontal" indicator="dots">
      <page id="home">
        <!-- Заголовок по центру -->
        <label align="center" y="5%" color="#fff" font="48">{time}</label>
        <label align="center" y="20%" color="#888">{status}</label>
        
        <!-- Бокс с центрированным текстом -->
        <label x="10%" y="35%" w="80%" h="60" 
               bgcolor="#333" radius="8"
               text-align="center center" font="32">
          {temperature}°C
        </label>
        
        <!-- Слайдер -->
        <label x="5%" y="55%" color="#aaa">Brightness:</label>
        <slider x="5%" y="62%" w="90%" min="0" max="100" bind="brightness"/>
        
        <!-- Кнопки -->
        <button x="5%" y="80%" w="42%" h="40" bgcolor="#f00" onclick="reset">
          Reset
        </button>
        <button x="52%" y="80%" w="42%" h="40" bgcolor="#06f" href="/settings">
          Settings
        </button>
      </page>
      
      <page id="stats">
        <label align="center center" color="#fff" font="32">
          Statistics
        </label>
      </page>
    </group>
    
    <page id="settings">
      <label align="center" y="5%" color="#fff" font="32">Settings</label>
      
      <label x="5%" y="18%" color="#aaa">Name:</label>
      <input x="5%" y="24%" w="90%" h="40" bind="userName" 
             placeholder="Your name" onenter="saveName"/>
      
      <label x="5%" y="38%" color="#aaa">Notifications:</label>
      <switch x="75%" y="36%" bind="notifications"/>
      
      <button align="center" y="80%" w="50%" h="40" bgcolor="#06f" href="/main">
        Back
      </button>
    </page>
  </ui>
  
  <state>
    <string name="time" default="00:00"/>
    <string name="status" default="Ready"/>
    <int name="temperature" default="22"/>
    <int name="brightness" default="50"/>
    <string name="userName" default=""/>
    <bool name="notifications" default="true"/>
  </state>
  
  <timer interval="1000" call="tick"/>
  
  <script language="lua">
    local sec = 0
    
    function tick()
      sec = sec + 1
      local m = math.floor(sec / 60) % 60
      local s = sec % 60
      state.time = string.format("%02d:%02d", m, s)
    end
    
    function reset()
      state.brightness = 50
      state.status = "Reset!"
    end
    
    function saveName()
      state.status = "Hello, " .. state.userName
    end
  </script>
</app>
```

---

## Буфер обмена

Долгое нажатие на текст в приложении или в WebView открывает окно копирования.
Сразу выделен весь текстовый блок. Чтобы скопировать часть, проведите по нужным
символам в окне и нажмите «Копировать». Стили и ссылки в буфер не переносятся.

В поле ввода долгое нажатие открывает панель команд. Пунктирная рамка выделяет всё,
два листа копируют выделение, ножницы вырезают его, планшет вставляет текст в позицию
курсора или заменяет выделение. При открытии панели экранная клавиатура временно
скрывается. Коснитесь экрана вне панели, чтобы закрыть её без изменений.

В полях `readonly` можно выделять и копировать текст. Из поля пароля нельзя копировать
и вырезать. Вставка учитывает ограничения поля, включая `maxlength`. Обычные приложения
и документы WebView используют один буфер. На устройстве он живёт в оперативной памяти
между запусками приложений до перезагрузки. В окне симулятора действует
[буфер компьютера](SIMULATOR.md#буфер-обмена). Скриптам прямой доступ к нему не предоставляется.

## Системные настройки

### Шторка

На главном экране проведите вниз. В приложении сделайте короткий свайп вниз от верхнего
края. Закрыть шторку можно свайпом вверх, крестиком или касанием за пределами панели.

- **Bluetooth** включает и выключает BLE. В симуляторе переключается состояние без связи с радио.
- **Автосон** включается и выключается коротким нажатием. Нажмите стрелку на плитке
  или удерживайте саму плитку, чтобы выбрать 15 или 30 секунд, 1, 2, 5 или 10 минут.
  Выбор времени включает автосон. Стрелка назад оставляет прежние настройки.
  При выключении автосна выбранное время сохраняется.
- **Яркость** регулируется от 5 до 100 % на ESP4848S040 и в симуляторе. У T-Watch 2020 и
  ESP8048W550 драйвер умеет только включать и выключать подсветку, поэтому ползунок скрыт.

На ESP4848S040 промежуточные уровни задаёт ШИМ с частотой 500 Гц и разрешением 12 бит.
Для полной яркости и выключения драйвер напрямую задаёт уровень GPIO38. Если надписи
пропадают в нижней части шкалы, откройте «Настройки → Экран → Калибровка». Нажмите
«Начать» и смотрите на надпись TelaOS. Через две секунды экран вернётся к полной
яркости. Ответьте «Да», если надпись была видна, или «Нет», если экран погас.

За шесть или семь проверок двоичный поиск определяет минимальный видимый уровень
в процентах. Кнопка «Сохранить» записывает его в `display.pwm_min` для этой панели.
Ноль или отсутствие ключа выбирает значение из конфигурации платы. Для ESP4848S040
[минимум 7 % измерен при 500 Гц](../src/hal/boards/esp4848s040/esp4848s040_config.h).
На других платах и в симуляторе исходный минимум равен нулю. При изменении частоты
ШИМ повторите измерение. Калибровка проверяет весь диапазон сигнала с нуля.
Ползунок и затемнение используют диапазон от действующего минимума до полной яркости.
При выходе без сохранения возвращаются прежний диапазон и выбранная яркость.

Параметры хранятся в `/system/config.yml` в LittleFS. Ползунок меняет подсветку сразу,
а записывает `display.brightness` при отпускании. Затемнение рассчитывается относительно
выбранного уровня. Первое касание восстанавливает его и не нажимает кнопку приложения.

Пока шторка открыта, экран не засыпает. После закрытия отсчёт начинается заново.
При выборе новой задержки в секции `power` вместе сохраняются `auto_sleep`, `sleep_timeout`
и два порога в секундах от начала бездействия. При задержке в минуту подсветка через
30 секунд снижается до 90 % выбранной яркости (`nudge_timeout`), через 45 секунд до 35 %
(`dim_timeout`), через 60 секунд гаснет. При более долгой задержке подсветка снижается
за те же 30 и 15 секунд до сна. При короткой задержке эти интервалы сокращаются до
половины и четверти задержки с округлением вниз. Повторный выбор того же времени
сохраняет заданные вручную пороги.

### Настройки устройства

Нажмите шестерёнку в шторке. Стрелка возвращает на уровень выше, крестик закрывает
настройки вместе со шторкой. Открытое приложение сохраняет свой документ и состояние.
Страницы описаны в [settings.bax](../data/system/settings.bax). Система строит только
открытую страницу в отдельном контексте BAX и подключает её кнопки к системным командам.
Для этой страницы нужен файл `/system/settings.bax` в LittleFS.

- **Экран** позволяет менять задержку автосна. На устройствах с регулируемой подсветкой
  можно также менять яркость и отключать обе ступени предварительного затемнения
  (`power.gradual_dim`). Сам автосон продолжает работать.
- **Дата и время** показывает местные дату и время. Нажмите на одно из значений,
  чтобы изменить его. Долгое нажатие на плюс или минус повторяет шаг. «Сохранить»
  переключает часы на ручное время. Стрелка назад отменяет правку. Редактор времени
  использует 24 часа, на главном экране доступен и 12-часовой формат с AM/PM.
- **Об устройстве** показывает версию TelaOS, модель процессора, свободную память
  и объём файлов в LittleFS.

При включённой синхронизации часы принимают время UTC от телефона по `sys sync`.
На плате после включения синхронизации обновление придёт при следующем обмене
с телефоном. При полном отключении питания сохранность хода часов зависит от аппаратных
часов реального времени. В [симуляторе](SIMULATOR.md#шторка) доступно время компьютера.

Пояс выбирается отдельно. «Авто» использует полученное при синхронизации смещение,
а до первой синхронизации на плате действует UTC. Вручную можно задать смещение
от UTC−12 до UTC+14 с шагом в 15 минут. Оно остаётся фиксированным при смене сезона.
Смена пояса и формата не изменяет UTC и длительность запущенных таймеров.

### Сеть

```html
<!-- Выключен (default) — экономия RAM -->
<app>
  <ui>...</ui>
</app>

<!-- Включен сразу -->
<app>
  <config>
    <network/>
  </config>
</app>

<!-- Включится при первом fetch() -->
<app>
  <config>
    <network mode="ondemand"/>
  </config>
</app>
```

---

## Roadmap (TODO)

### Виджеты

- `arc` — дуга/круговой прогресс
- `bar` — линейный прогресс-бар
- `spinner` — индикатор загрузки
- `chart` — графики
- `list` — список с прокруткой
- `roller` — барабанный селектор

### Фичи

- Вложенные группы
- Анимации
- Условный рендеринг (`visible="{!isLoading}"`)
