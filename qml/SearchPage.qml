import QtQuick
import QtQuick.Layouts
import "theme.js" as Theme

// Search: it queries the active source (yt-dlp) and plays on click.
// Minimalist: a single surface field, the state in text and a
// VIRTUALIZED list (ListView) so all the results are not materialized at once.
Item {
    id: page

    signal playRequested(var list, int index)
    // Right click: asks for the context menu of that track (x/y in window
    // coordinates).
    signal trackContextRequested(var track, real x, real y)
    // Swipe a row to the left: add the track to the queue.
    signal enqueueRequested(var track)
    // Artists mode: the field looks for artists (and opens their discography
    // on click).
    // The chosen mode is remembered between sessions.
    signal artistRequested(var artist)
    // A playlist of the search results was clicked: it opens like any other
    // list, without saving it first.
    signal playlistRequested(var playlist)

    // Small play / enqueue action shown on each result row. On touch it is
    // always visible; on desktop it fades in on row hover. Clicking it does
    // not reach the row MouseArea, so no context menu opens.
    component QuickAction: Rectangle {
        id: qa
        property string icon: "play"
        property bool revealed: false
        signal clicked()
        width: 26
        height: 26
        radius: Theme.rXl
        antialiasing: true
        // Always visible: a play affordance that only appears on hover
        // is invisible on touch and easy to miss with a mouse.
        opacity: 1
        Behavior on opacity { NumberAnimation { duration: Theme.fastMs } }
        color: qaMa.containsMouse ? Theme.hover(Sys.bg) : "transparent"
        Behavior on color { ColorAnimation { duration: Theme.fastMs } }
        Glyph {
            anchors.centerIn: parent
            width: 15; height: 15
            kind: qa.icon
            color: qaMa.containsMouse ? Theme.accentOn(Sys.accent, Sys.bg)
                                      : Theme.tDim(Sys.bg, Sys.text)
        }
        MouseArea {
            id: qaMa
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: (mouse) => { mouse.accepted = true; qa.clicked() }
        }
    }

    property bool artistMode: false
    // Results of the last artist search ({ name, browseId, thumb, subtitle });
    // only relevant in artists mode.
    property var artistResults: []
    // Is an artist search running? (its process does not use catalog.busy).
    property bool artistBusy: false
    // Playlists of the last search ({ title, id, thumb, subtitle }).
    property var playlistResults: []

    // ---- results per source ---------------------------------------------
    // The search queries ALL the sources at once. Here the groups are
    // flattened into a single list: first YouTube Music, then SoundCloud,
    // and behind them the sources that are still locked (they show their
    // name and the note, so it is clear what is missing).
    readonly property var flatResults: {
        const out = []
        let ti = 0
        // The artists rail travels as the first row (not as the ListView
        // header: on Android the header kept its height but the rows were
        // laid out over it, so the cards never showed).
        if (!page.artistMode && page.playlistResults.length > 0)
            out.push({ secHead: true, sec: "", note: "", playlistsRail: true })
        if (!page.artistMode && page.artistResults.length > 0)
            out.push({ secHead: true, sec: "", note: "", artistsRail: true })
        const groups = catalog.resultsBySource
        for (let i = 0; i < groups.length; i++) {
            const g = groups[i]
            const name = String(g.name || "")
            const items = g.items || []
            if (items.length === 0) {
                if (g.locked === true)
                    out.push({ secHead: true, sec: name, note: "bloqueada" })
                continue
            }
            out.push({ secHead: true, sec: name, note: "" })
            for (let j = 0; j < items.length; j++) {
                const t = items[j]
                out.push({ secHead: false, track: t, ti: ti++,
                           title: t.title || "", artist: t.artist || "",
                           thumb: t.thumb || "", url: t.url || "",
                           duration: t.duration, liked: t.liked })
            }
        }
        return out
    }
    // The tracks in flat order: it is the list that is played on click.
    readonly property var flatTracks: {
        const out = []
        for (let i = 0; i < page.flatResults.length; i++) {
            const r = page.flatResults[i]
            if (!r.secHead && r.track)
                out.push(r.track)
        }
        return out
    }

    Component.onCompleted: {
        page.artistMode = (typeof appcfg !== "undefined")
                          && appcfg.get("searchArtistMode") === "true"
        page.refreshSearchHistory()
    }
    onVisibleChanged: if (visible) page.refreshSearchHistory()

    // Changes the mode and refreshes the list with the new mode (if there is a query).
    function setArtistMode(v) {
        if (v === page.artistMode)
            return
        page.artistMode = v
        if (typeof appcfg !== "undefined") {
            appcfg.set("searchArtistMode", v ? "true" : "false")
            appcfg.save()
        }
        page.lastQuery = ""
        page.autoSearch()
    }

    // The leftover wheel (list at the edge or pointer over the field) stays
    // in the page: it never drags into a parent container.
    WheelHandler { onWheel: (event) => { event.accepted = true } }

    function sourceEntry(id) {
        const l = sources.list
        for (var i = 0; i < l.length; i++)
            if (l[i].id === id)
                return l[i]
        return null
    }
    readonly property var src: sourceEntry(sources.activeId)
    readonly property bool locked: !src || src.status !== "ready"

    readonly property int rowHeight: Theme.rowH

    // Total de resultados visibles: canciones, artistas y listas. En modo
    // artistas solo cuenta la rejilla de artistas.
    readonly property int resultCount: page.artistMode
        ? page.artistResults.length
        : page.flatTracks.length + page.artistResults.length
          + page.playlistResults.length

    // Fade suave de los resultados cuando cambia la query. La bajada al
    // escribir y la subida al llegar los resultados se animan en el Panel.
    property real resultsOpacity: 1
    onLastQueryChanged: {
        if (lastQuery !== "") {
            resultsOpacity = 0.15
            resultsFadeTimer.restart()
        }
    }
    Timer {
        id: resultsFadeTimer
        interval: Theme.slowMs
        repeat: false
        onTriggered: if (!catalog.busy && !page.artistBusy) page.resultsOpacity = 1
    }

    // ---- predictive search (search-as-you-type) -------------------------
    // While typing, after a brief pause it searches by itself (without
    // pressing Enter). The
    // engine (Catalog) is a single QProcess: if an operation is already
    // running a new search FAILS with "Wait for the current operation to
    // finish". That is why, before searching, catalog.busy is checked and,
    // if it is busy,
    // it schedules a short retry instead of calling directly.
    property int debounceMs: 160        // typing pause before searching
    property int minQuery: 2            // minimum length to search on its own
    property int retryMs: 250           // wait between retries (backend busy)
    property int retryMax: 40           // retry cap (≈10 s): never in a loop
    property int retryCount: 0
    property string lastQuery: ""       // last query sent (it avoids repeating it)
    property string pendingQuery: ""    // query waiting for the backend to be free
    // True only for the search that comes from Enter / a chip / "search the
    // artist": that one queries every source. The predictive one (typing
    // pause) only asks the fast source, like the phone does.
    property bool explicitSearch: false

    // Only place that calls catalog.search()/searchArtists(): centralising
    // the busy check here avoids the "operation in progress" error. If the
    // backend is busy it stores the query and retries shortly (with a
    // cap
    // on the retries).
    function dispatchSearch(q) {
        q = String(q || "").trim()
        if (q.length === 0)
            return
        if (page.artistMode) {
            // The artists run through their own backend process
            // (m_artistProc): the busy of the songs does not affect them.
            page.lastQuery = q
            page.artistBusy = true
            catalog.searchArtists(q)
            return
        }
        if (catalog.busy) {
            if (retryCount >= retryMax) {   // busy for too long: it gives up
                pendingQuery = ""
                retryCount = 0
                return
            }
            retryCount++
            pendingQuery = q
            retryTimer.restart()
            return
        }
        retryCount = 0
        pendingQuery = ""
        page.lastQuery = q
        results.positionViewAtBeginning()   // every new search starts at the top
        // While typing only the fast source answers; Enter queries them
        // all (see runSearch).
        catalog.searchAll(q, page.explicitSearch)
        page.explicitSearch = false
        // And in parallel the artists (they run in their own backend process):
        // they show up as a section at the top of the list, without having to
        // change the mode.
        if (q.length >= 2) {
            catalog.searchArtists(q)
            catalog.searchPlaylists(q)
        }
    }

    // Explicit search: Enter, a History chip or "Search the artist". It
    // does go through the recent searches history (as before).
    function runSearch() {
        const q = String(input.text || "").trim()
        if (q.length === 0)
            return
        page.lastQuery = ""       // Enter relaunches it even if it repeats the query
        pushHistory(q)
        page.explicitSearch = true
        dispatchSearch(q)
    }

    // Predictive search (fired by the debounce). It does NOT touch the
    // history: every prefix typed would be stored. The history stays for
    // explicit searches (Enter / chips) and does not re-run the SAME
    // query.
    function autoSearch() {
        const q = String(input.text || "").trim()
        if (q.length < minQuery || q === lastQuery)
            return
        dispatchSearch(q)
    }

    // Typing pause: every keystroke restarts it, so the search only runs
    // when the user stops (one search per pause, not per character).
    Timer {
        id: debounceTimer
        interval: page.debounceMs
        repeat: false
        onTriggered: page.autoSearch()
    }

    // Retry while the backend is busy: once per trigger and it only
    // reschedules if it is still busy, capped at retryMax (no loops).
    Timer {
        id: retryTimer
        interval: page.retryMs
        repeat: false
        onTriggered: page.dispatchSearch(page.pendingQuery)
    }

    // The artists arrive: the list is painted (the process emits even if the
    // page is not visible: it is ignored if we are no longer in artists
    // mode).
    Connections {
        target: catalog
        function onArtistsReady(artists) {
            // The artists arrive in both modes: in the songs mode they are
            // a section at the top of the list, in the artist mode they are
            // the list itself.
            page.artistBusy = false
            page.artistResults = artists || []
            if (page.artistMode)
                results.positionViewAtBeginning()
        }
        function onPlaylistsReady(playlists) {
            page.playlistResults = playlists || []
        }
        function onBusyChanged() {
            if (!catalog.busy && !page.artistBusy && page.lastQuery !== "")
                page.resultsOpacity = 1
        }
    }

    // Ctrl+K (advertised in Home): jumps to Search with the field focused
    // and ready to type, without clearing what was already there.
    function focusField() {
        input.forceActiveFocus()
        input.selectAll()
    }

    // External API (History chips in Home): it fills the field and searches.
    function startSearch(q) {
        // Assigning the text fires onTextChanged, which restarted the
        // debounce and launched the SAME query a second time ~400 ms later.
        // One chip tap must cost one API call.
        page._settingText = true
        input.text = String(q || "")
        page._settingText = false
        runSearch()
        input.forceActiveFocus()
        input.selectAll()
    }

    property bool _settingText: false

    // ---- search history (appcfg, "searchHistory" key) -------------------
    // JSON: [{ "q": text, "t": timestamp }...], max 20, no duplicates.
    property var searchHistory: []

    function refreshSearchHistory() {
        var arr = []
        if (typeof appcfg !== "undefined") {
            try {
                arr = JSON.parse(String(appcfg.get("searchHistory") || "[]")) || []
            } catch (e) {
                arr = []
            }
        }
        const out = []
        for (var i = 0; i < arr.length && out.length < 20; i++) {
            const e = arr[i]
            if (e && typeof e.q === "string" && e.q.length > 0)
                out.push({ q: e.q, t: Number(e.t || 0) })
        }
        searchHistory = out
    }

    function pushHistory(q) {
        if (typeof appcfg === "undefined")
            return
        var arr = []
        try {
            arr = JSON.parse(String(appcfg.get("searchHistory") || "[]")) || []
        } catch (e) {
            arr = []
        }
        var out = [{ q: q, t: Date.now() }]
        for (var i = 0; i < arr.length && out.length < 20; i++) {
            const e = arr[i]
            if (!e || typeof e.q !== "string" || e.q.length === 0)
                continue
            if (e.q === q)          // no duplicates (it moves to the top)
                continue
            out.push({ q: e.q, t: Number(e.t || 0) })
        }
        try {
            appcfg.set("searchHistory", JSON.stringify(out))
            appcfg.save()
        } catch (e2) {
            // without persistent history: the search keeps working
        }
        refreshSearchHistory()
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.s5
        spacing: Theme.s3

        LockedPanel {
            visible: page.locked
            Layout.alignment: Qt.AlignHCenter
            sourceName: page.src ? page.src.name : ""
            note: page.src ? page.src.note : ""
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: !page.locked
            spacing: Theme.s3

            // ---- search field (thin line) -----------------------------
            // Minimal: no grey capsule and no closed border, just a line
            // below that lights up with the focus. The rest of the view
            // rules: here what matters is the list.
            Panel {
                id: field
                Layout.fillWidth: true
                Layout.preferredHeight: 44
                radius: Theme.rPill
                antialiasing: true
                color: "transparent"
                borderWidth: 0

                // The field's line.
                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: input.activeFocus ? Sys.accent
                                            : Theme.alpha(Sys.text, 0.14)
                    Behavior on color { ColorAnimation { duration: Theme.fastMs } }
                }

                Glyph {
                    id: searchIcon
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.s4
                    anchors.verticalCenter: parent.verticalCenter
                    width: 16
                    height: 16
                    kind: "search"
                    color: input.activeFocus ? Theme.accentOn(Sys.accent, Sys.bg) : Theme.tDim(Sys.bg, Sys.text)
                    Behavior on color { ColorAnimation { duration: Theme.fastMs } }
                }

                TextInput {
                    id: input
                    anchors.left: searchIcon.right
                    anchors.leftMargin: Theme.s2
                    anchors.right: clearBtn.left
                    anchors.rightMargin: Theme.s2
                    anchors.verticalCenter: parent.verticalCenter
                    color: Sys.text
                    font.pixelSize: Theme.tBase
                    clip: true
                    selectByMouse: true
                    // The hidden Items keep the focus in QML: when changing
                    // tab the box stayed alive and the keyboard reached it
                    // ("it typed on its own from other pages"). The focus
                    // is released
                    // as soon as the box stops being visible.
                    onVisibleChanged: if (!visible) focus = false
                    Keys.onReturnPressed: { event.accepted = true; page.runSearch() }
                    Keys.onEnterPressed: { event.accepted = true; page.runSearch() }
                    // Predictive search: every change restarts the pause; if
                    // there are still
                    // not enough characters it does not search (the wait is cancelled).
                    onTextChanged: {
                        if (page._settingText) {
                            debounceTimer.stop()
                            return
                        }
                        if (input.text.trim().length < page.minQuery) {
                            debounceTimer.stop()
                            page.pendingQuery = ""
                            return
                        }
                        debounceTimer.restart()
                    }
                }
                Text {
                    visible: input.text.length === 0
                    anchors.left: input.left
                    anchors.verticalCenter: parent.verticalCenter
                    width: input.width
                    text: qsTr("¿Qué quieres escuchar en %1?")
                          .arg(page.src ? page.src.name : "")
                    color: Theme.tDim(Sys.bg, Sys.text)
                    font.pixelSize: Theme.tBase
                    elide: Text.ElideRight
                }
                Rectangle {
                    id: clearBtn
                    visible: input.text.length > 0
                    width: Theme.rowThin
                    height: Theme.rowThin
                    radius: Theme.rPill
                    antialiasing: true
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.s2
                    anchors.verticalCenter: parent.verticalCenter
                    color: clearMa.containsMouse ? Theme.hover(Theme.sAlt(Sys.bg, Sys.text)) : "transparent"
                    Behavior on color { ColorAnimation { duration: Theme.fastMs } }
                    Glyph {
                        anchors.centerIn: parent
                        width: 11
                        height: 11
                        kind: "x"
                        color: clearMa.containsMouse ? Theme.accentOn(Sys.accent, Sys.bg) : Theme.tDim(Sys.bg, Sys.text)
                    }
                    MouseArea {
                        id: clearMa
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: { input.text = ""; input.forceActiveFocus() }
                    }
                }
            }

            // Contador debajo del campo: cambia al escribir y al llegar
            // resultados, sin ocupar altura fija (no desplaza la lista).
            Text {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.s1
                visible: page.lastQuery !== ""
                text: (catalog.busy || page.artistBusy)
                      ? qsTr("Buscando…")
                      : qsTr("%1 resultados").arg(page.resultCount)
                color: Theme.tDim(Sys.bg, Sys.text)
                font.pixelSize: Theme.tSm
                elide: Text.ElideRight
            }

            // ---- mode: Songs / Artists --------------------------------------
            // The same voice as the field, two targets. The chosen one is
            // remembered.
            RowLayout {
                Layout.leftMargin: Theme.s2
                spacing: Theme.s2
                Repeater {
                    model: 2
                    delegate: Rectangle {
                        id: modePill
                        required property int index
                        readonly property bool on: (index === 0) ? !page.artistMode
                                                                 : page.artistMode
                        width: modeLabel.implicitWidth + Theme.pillHPad * 2
                        height: Theme.pillH
                        radius: Theme.rPill
                        antialiasing: true
                        color: modePill.on ? Theme.accentOn(Sys.accent, Sys.bg) : "transparent"
                        border.width: modePill.on ? 0 : 1
                        border.color: Theme.alpha(Sys.text, 0.28)
                        Behavior on color { ColorAnimation { duration: Theme.fastMs } }
                        Text {
                            id: modeLabel
                            anchors.centerIn: parent
                            text: index === 0 ? qsTr("Canciones") : qsTr("Artistas")
                            color: modePill.on ? Sys.bg : Theme.tDim(Sys.bg, Sys.text)
                            font.pixelSize: Theme.tSm
                            font.weight: modePill.on ? Font.DemiBold : Font.Normal
                        }
                        MouseArea {
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                if (typeof sfx !== "undefined") sfx.play("tap")
                                page.setArtistMode(modePill.index === 1)
                            }
                        }
                    }
                }
            }

            // ---- recent searches: chips to re-run a query -----------------
            // Same history as Home (appcfg "searchHistory"). Tapping uses
            // startSearch: it fills the field and runs the normal search path.
            ListView {
                id: histChips
                Layout.fillWidth: true
                Layout.preferredHeight: Theme.pillH
                visible: page.searchHistory.length > 0
                orientation: ListView.Horizontal
                spacing: Theme.s2
                clip: true
                model: page.searchHistory
          reuseItems: true
                cacheBuffer: 400
                boundsBehavior: Flickable.StopAtBounds

                delegate: Rectangle {
                    id: histChip
                    required property var modelData

                    height: Theme.pillH
                    radius: Theme.rPill
                    antialiasing: true
                    width: Math.min(histTxt.implicitWidth + Theme.pillHPad * 2, 260)
                    color: histChipMa.containsMouse ? Sys.accentDim : Theme.sAlt(Sys.bg, Sys.text)
                    Behavior on color { ColorAnimation { duration: Theme.fastMs } }

                    RowLayout {
                        anchors.centerIn: parent
                        spacing: Theme.s2
                        Glyph {
                            Layout.preferredWidth: 12
                            Layout.preferredHeight: 12
                            kind: "search"
                            color: histChipMa.containsMouse ? Theme.accentOn(Sys.accent, Sys.bg) : Theme.tDim(Sys.bg, Sys.text)
                        }
                        Text {
                            id: histTxt
                            text: histChip.modelData.q
                            color: histChipMa.containsMouse ? Theme.accentOn(Sys.accent, Sys.bg) : Theme.tDim(Sys.bg, Sys.text)
                            font.pixelSize: Theme.tSm
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                            width: Math.min(implicitWidth, 220)
                            Behavior on color { ColorAnimation { duration: Theme.fastMs } }
                        }
                    }

                    MouseArea {
                        id: histChipMa
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (typeof sfx !== "undefined") sfx.play("tap")
                            page.startSearch(histChip.modelData.q)
                        }
                    }
                }
            }

            // ---- state ----------------------------------------------------
            Text {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.s1
                visible: catalog.busy || page.artistBusy
                text: page.artistMode ? qsTr("Buscando artistas…")
                      : (catalog.multiSearching ? qsTr("Buscando en todas las fuentes…")
                                                : qsTr("Buscando…"))
                color: Theme.tDim(Sys.bg, Sys.text)
                font.pixelSize: Theme.tSm
            }
            Text {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.s1
                visible: !catalog.busy && !page.artistMode
                         && page.flatTracks.length > 0
                text: qsTr("%1 resultados para «%2»")
                      .arg(page.flatTracks.length).arg(catalog.resultsQuery)
                color: Theme.tDim(Sys.bg, Sys.text)
                font.pixelSize: Theme.tSm
                elide: Text.ElideRight
            }
            Text {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.s1
                visible: page.artistMode && !page.artistBusy && page.artistResults.length > 0
                text: qsTr("%1 artistas para «%2»")
                      .arg(page.artistResults.length).arg(page.lastQuery)
                color: Theme.tDim(Sys.bg, Sys.text)
                font.pixelSize: Theme.tSm
                elide: Text.ElideRight
            }

            // ---- results (virtualized list) — no box --------------------
            // Like the rest of the app, the content goes flat over the
            // background: the list does not live inside a grey box.
            Panel {
                id: resultsIsland
                Layout.fillWidth: true
                Layout.fillHeight: true
                radius: Theme.rPanel
                antialiasing: true
                color: "transparent"
                clipContent: true
                // Fade suave al cambiar la query (sin shaders).
                opacity: page.resultsOpacity
                Behavior on opacity { NumberAnimation { duration: Theme.slowMs } }

                ListView {
                    id: results
                    anchors.fill: parent
                    anchors.margins: Theme.s2
                    visible: !page.artistMode
                    clip: true
                    model: page.flatResults
                    spacing: Theme.s1
                    boundsBehavior: Flickable.StopAtBounds
              reuseItems: true
                    cacheBuffer: 600

                // When new results arrive, it cooks the first tracks: a
                // click on the list header sounds right away. It cooks
                // a few of them (not only the first) because, without
                // discarding the hover prefetch already in flight, they all
                // finish and the whole list answers fast.
                onCountChanged: {
                    const arr = page.flatTracks
                    // Eight whole files per search on mobile data is a lot;
                    // on a metered connection none of them is downloaded.
                    const n = catalog.metered ? 0 : Math.min(8, arr ? arr.length : 0)
                    for (let i = 0; i < n; i++) {
                        const t = arr[i]
                        if (t && t.url)
                            player.prefetch(t.url)
                    }
                }

                delegate: Rectangle {
                    id: rrow
                    required property int index
                    required property var modelData

                    // Artist rows have no track buttons.
                    readonly property bool isArtist: rrow.modelData.kind === "artist"
                    // First rows: the playlists and the artists of the
                    // search, as cover cards.
                    readonly property bool isPlaylistRail: rrow.modelData.playlistsRail === true
                    readonly property bool isRail: rrow.modelData.artistsRail === true

                    width: ListView.view.width
                    // The source headers are a short row; the tracks,
                    // a normal row (the same as the playlist rows).
                    height: isPlaylistRail ? plRailCol.implicitHeight
                          : (isRail ? railCol.implicitHeight
                                    : (rrow.modelData.secHead ? 30 : Theme.rowH))
                    radius: Theme.rMd
                    antialiasing: true
                    color: !rrow.modelData.secHead && rrowMouse.containsMouse
                           ? Theme.hover(Sys.bg) : "transparent"
                    Behavior on color { ColorAnimation { duration: Theme.fastMs } }
                    // Escala al hover en filas (solo escritorio).
                    scale: (!Theme.touch && !rrow.modelData.secHead
                            && rrowMouse.containsMouse) ? 1.01 : 1
                    Behavior on scale { NumberAnimation { duration: Theme.fastMs } }

                    // ---- source header (YT, SoundCloud, …) --------------------
                    Text {
                        visible: rrow.modelData.secHead === true
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.s3
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: Theme.s3
                        text: String(rrow.modelData.sec || "").toUpperCase()
                        color: Theme.tDim(Sys.bg, Sys.text)
                        font.pixelSize: Theme.tXs
                        font.weight: Font.DemiBold
                        font.letterSpacing: 1.4
                        opacity: 0.85
                    }
                    Text {
                        visible: rrow.modelData.secHead === true
                                  && rrow.modelData.note === "bloqueada"
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.s3
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: Theme.s3
                        text: qsTr("— bloqueada, necesita credenciales")
                        color: Theme.tDim(Sys.bg, Sys.text)
                        font.pixelSize: Theme.tXs
                        opacity: 0.6
                    }

                    readonly property real dx: swipe.active ? swipe.activeTranslation.x : 0
                    readonly property bool willEnqueue: dx <= -80

                    // Discreet hint while swiping: "Enqueue".
                    Row {
                        visible: !rrow.modelData.secHead
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.s4
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.s2
                        opacity: Math.min(1, -rrow.dx / 80)
                        Glyph {
                            anchors.verticalCenter: parent.verticalCenter
                            width: 16; height: 16
                            kind: "queue"
                            color: Theme.accentOn(Sys.accent, Sys.bg)
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Encolar")
                            color: Theme.accentOn(Sys.accent, Sys.bg)
                            font.pixelSize: Theme.tSm
                            font.weight: Font.DemiBold
                        }
                    }

                    MouseArea {
                        id: rrowMouse
                        anchors.fill: parent
                        enabled: !rrow.modelData.secHead
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        // Long press = right click on touch (the row menu).
                        property bool menuHeld: false
                        onPressAndHold: {
                            if (rrow.modelData.secHead)
                                return
                            rrowMouse.menuHeld = true
                            const p = mapToItem(null, mouseX, mouseY)
                            page.trackContextRequested(rrow.modelData, p.x, p.y)
                        }
                        // On hover, pre-resolve that track with
                        // priority: if the click lands right away, it already sounds.
                        onContainsMouseChanged: if (containsMouse && rrow.modelData
                                                     && rrow.modelData.url)
                                                    if (!catalog.metered)
                                                        player.prefetchFront(rrow.modelData.url)
                        onClicked: (mouse) => {
                            if (rrowMouse.menuHeld) {
                                rrowMouse.menuHeld = false
                                return
                            }
                            if (typeof sfx !== "undefined") sfx.play("tap")
                            if (mouse.button === Qt.RightButton) {
                                const p = mapToItem(null, mouse.x, mouse.y)
                                page.trackContextRequested(rrow.modelData, p.x, p.y)
                            } else if (rrow.modelData.kind === "artist") {
                                // It is an artist: its page is opened.
                                page.artistRequested(rrow.modelData.map)
                            } else {
                                page.playRequested(page.flatTracks, rrow.modelData.ti)
                            }
                        }
                    }

                    // Swipe to the left to add to the queue.
                    DragHandler {
                        id: swipe
                        enabled: !rrow.modelData.secHead
                        xAxis.enabled: true
                        yAxis.enabled: false
                        target: null
                        onActiveChanged: if (!active && rrow.willEnqueue)
                                             page.enqueueRequested(rrow.modelData)
                    }

                    // ---- track row: same layout as the playlist view --------
                    RowLayout {
                        visible: !rrow.modelData.secHead
                        anchors.fill: parent
                        anchors.leftMargin: Theme.s3
                        anchors.rightMargin: Theme.s3
                        spacing: Theme.s3
                        transform: Translate { x: rrow.dx }

                        // Thumbnail: the search is a "browse" view, so the
                        // cover helps to recognise the track at a glance.
                        Rectangle {
                            Layout.alignment: Qt.AlignVCenter
                            Layout.preferredWidth: 40
                            Layout.preferredHeight: 40
                            radius: Theme.rMd
                            antialiasing: true
                            color: Theme.sAlt(Sys.bg, Sys.text)
                            RoundedArt {
                                anchors.fill: parent
                                source: rrow.modelData.thumb || ""
                                radiusSpec: Theme.rMd
                            }
                            Glyph {
                                anchors.centerIn: parent
                                width: 16
                                height: 16
                                visible: String(rrow.modelData.thumb || "") === ""
                                kind: "music"
                                color: Theme.tDim(Sys.bg, Sys.text)
                            }
                        }

                        // Fixed-width slot: title position never moves when
                        // the actions fade in on hover.
                        Item {
                            Layout.preferredWidth: 60
                            Layout.preferredHeight: 26
                            visible: !rrow.isArtist && !rrow.modelData.secHead
                            Row {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 4
                                QuickAction {
                                    icon: "play"
                                    revealed: rrowMouse.containsMouse
                                    onClicked: {
                                        if (typeof sfx !== "undefined") sfx.play("play")
                                        page.playRequested(page.flatTracks, rrow.modelData.ti)
                                    }
                                }
                                QuickAction {
                                    icon: "plus"
                                    revealed: rrowMouse.containsMouse
                                    onClicked: {
                                        if (typeof sfx !== "undefined") sfx.play("tap")
                                        page.enqueueRequested(rrow.modelData)
                                    }
                                }
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1
                            Text {
                                Layout.fillWidth: true
                                text: rrow.modelData.title || ""
                                color: Sys.text
                                font.pixelSize: Theme.tLg
                                elide: Text.ElideRight
                                maximumLineCount: 1
                            }
                            Text {
                                Layout.fillWidth: true
                                text: rrow.modelData.artist || ""
                                color: Theme.tDim(Sys.bg, Sys.text)
                                font.pixelSize: Theme.tMd
                                elide: Text.ElideRight
                                maximumLineCount: 1
                            }
                        }

                        // Heart: the same button as in the playlist rows.
                        LikeButton {
                            id: rrowLike
                            Layout.alignment: Qt.AlignVCenter
                            visible: !rrow.isArtist
                            interactive: catalog.loginState === "ok"
                                         && catalog.videoIdOf(
                                                rrow.modelData.url) !== ""
                            revealed: rrowMouse.containsMouse
                            liked: {
                                const rev = catalog.likedRevision
                                if (!rrow.modelData)
                                    return false
                                if (catalog.likedReady)
                                    return catalog.isLiked(rrow.modelData.url)
                                return rrow.modelData.liked === true
                            }
                            onToggled: {
                                if (rrow.modelData)
                                    catalog.toggleLiked(rrow.modelData.url,
                                                        rrowLike.liked)
                            }
                        }

                        Text {
                            Layout.alignment: Qt.AlignVCenter
                            visible: !rrow.isArtist
                            text: Theme.mmss(rrow.modelData.duration)
                            color: Theme.tDim(Sys.bg, Sys.text)
                            font.pixelSize: Theme.tMd
                        }

                        // Track menu (⋮): the same as in the playlist rows.
                        Rectangle {
                            Layout.alignment: Qt.AlignVCenter
                            Layout.preferredWidth: 26
                            Layout.preferredHeight: 26
                            visible: !rrow.isArtist
                            radius: Theme.rXl
                            antialiasing: true
                            color: rrowMoreMa.containsMouse ? Theme.hover(Sys.bg)
                                                            : "transparent"
                            Behavior on color { ColorAnimation { duration: Theme.fastMs } }
                            Glyph {
                                anchors.centerIn: parent
                                width: 15; height: 15
                                kind: "ellipsis"
                                color: rrowMoreMa.containsMouse
                                       ? Theme.accentOn(Sys.accent, Sys.bg)
                                       : Theme.tDim(Sys.bg, Sys.text)
                            }
                            MouseArea {
                                id: rrowMoreMa
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: (mouse) => {
                                    if (typeof sfx !== "undefined") sfx.play("tap")
                                    const p = rrowMoreMa.mapToItem(null, mouse.x, mouse.y)
                                    page.trackContextRequested(rrow.modelData, p.x, p.y)
                                }
                            }
                        }
                    }

                    // ---- playlists rail (first row of the list) ---------
                    // Cover cards: tap opens the list itself, without
                    // saving it to the library first.
                    Column {
                        id: plRailCol
                        visible: rrow.isPlaylistRail
                        width: parent.width
                        spacing: Theme.s2
                        z: 2

                        Text {
                            width: parent.width
                            leftPadding: Theme.s1
                            topPadding: Theme.s1
                            text: qsTr("LISTAS")
                            color: Theme.tDim(Sys.bg, Sys.text)
                            font.pixelSize: Theme.tXs
                            font.weight: Font.DemiBold
                            font.letterSpacing: 1.4
                            opacity: 0.85
                        }
                        ListView {
                            id: playlistRail
                            width: parent.width
                            height: playlistRail.cardW + Theme.cardLineH(Theme.tMd)
                                    + Theme.cardLineH(Theme.tSm) + Theme.s1
                            orientation: ListView.Horizontal
                            reuseItems: true
                            cacheBuffer: 400
                            spacing: Theme.s3
                            clip: true
                            interactive: true
                            model: page.playlistResults
                            boundsBehavior: Flickable.StopAtBounds
                            readonly property int cardW: Theme.touch ? 112 : 132

                            delegate: CoverCard {
                                required property var modelData
                                width: playlistRail.cardW
                                height: playlistRail.height
                                name: modelData.title || ""
                                subtitle: modelData.subtitle || ""
                                thumb: modelData.thumb || ""
                                onClicked: page.playlistRequested(modelData)
                            }
                        }
                        Item { width: 1; height: Theme.s2 }
                    }

                    // ---- artists rail (second row of the list) ----------
                    // Cover cards: tap opens the artist page.
                    Column {
                        id: railCol
                        visible: rrow.isRail
                        width: parent.width
                        spacing: Theme.s2
                        z: 2

                        Text {
                            width: parent.width
                            leftPadding: Theme.s1
                            topPadding: Theme.s1
                            text: qsTr("ARTISTAS")
                            color: Theme.tDim(Sys.bg, Sys.text)
                            font.pixelSize: Theme.tXs
                            font.weight: Font.DemiBold
                            font.letterSpacing: 1.4
                            opacity: 0.85
                        }
                        ListView {
                            id: artistRail
                            width: parent.width
                            height: artistRail.cardW + Theme.cardLineH(Theme.tMd)
                                    + Theme.cardLineH(Theme.tSm) + Theme.s1
                            orientation: ListView.Horizontal
                            reuseItems: true
                            cacheBuffer: 400
                            spacing: Theme.s3
                            clip: true
                            interactive: true
                            model: page.artistResults
                            boundsBehavior: Flickable.StopAtBounds
                            readonly property int cardW: Theme.touch ? 112 : 132

                            delegate: CoverCard {
                                required property var modelData
                                width: artistRail.cardW
                                height: artistRail.height
                                name: modelData.name || ""
                                subtitle: modelData.subtitle || ""
                                thumb: modelData.thumb || ""
                                onClicked: page.artistRequested(modelData)
                            }
                        }
                        Item { width: 1; height: Theme.s2 }
                    }
                }
                }

                // ---- artists (artists mode): cards in a grid ----------------
                GridView {
                    id: artistGrid
                    reuseItems: true
                    cacheBuffer: 800
                    anchors.fill: parent
                    anchors.margins: Theme.s2
                    visible: page.artistMode
                    clip: true
                    model: page.artistResults
                    boundsBehavior: Flickable.StopAtBounds
                    // GridView has no "spacing": the air is the gap left
                    // between the cell and the card.
                    readonly property int gap: Theme.s3
                    readonly property int cols: Theme.touch ? 3
                                               : Math.max(3, Math.floor(width / 168))
                    cellWidth: Math.floor(width / cols)
                    cellHeight: cellWidth + Theme.cardLineH(Theme.tMd)
                                + Theme.cardLineH(Theme.tSm) + Theme.s1

                    delegate: CoverCard {
                        required property var modelData
                        width: artistGrid.cellWidth - artistGrid.gap
                        height: artistGrid.cellHeight - artistGrid.gap
                        name: modelData.name || ""
                        subtitle: modelData.subtitle || ""
                        thumb: modelData.thumb || ""
                        onClicked: page.artistRequested(modelData)
                    }
                }
            }

            // ---- empty / help ---------------------------------------------
            // Empty state: centred text with air, no box. It is the same
            // quiet voice as the "locked" state: the hierarchy is the air.
            Text {
                Layout.fillWidth: true
                Layout.maximumWidth: 520
                Layout.alignment: Qt.AlignHCenter
                Layout.topMargin: Theme.s5
                visible: !catalog.busy && !page.artistBusy
                         && (page.artistMode
                             ? page.artistResults.length === 0
                             : catalog.results.length === 0)
                text: page.artistMode
                      ? qsTr("Escribe un nombre: al abrir un artista tienes su discografía entera, del disco más nuevo al más antiguo, con «Reproducir todo» y aleatorio.")
                      : qsTr("Escribe al menos %1 letras y los resultados aparecen solos (también puedes pulsar Enter). Se usa la extracción directa de la fuente: sin anuncios, sin navegador.")
                            .arg(page.minQuery)
                color: Theme.tDim(Sys.bg, Sys.text)
                font.pixelSize: Theme.tMd
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                lineHeight: 1.35
            }
        }
    }
}
