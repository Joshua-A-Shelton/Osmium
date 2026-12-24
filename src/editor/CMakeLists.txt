# editor: views and, later, cursors, commands and keymaps (spec §6.3).
# The first piece is the read-only file view of M1.
#
# Two libraries, so the parts that need no GPU can be unit tested
# (spec §12.3) without linking the renderer:
#   osmium_document: documents, editing them (Buffer), opening and saving
#                    them (FileSession), the windows, panes and tabs
#                    they're in (Workspace), settings, themes, languages and
#                    their colors, the commands and what the palette, quick open and menus list, and how text is laid out
#                    in columns.
#   osmium_editor:   the views that draw them.
add_library(osmium_document STATIC
    Brackets.h
    Brackets.cpp
    BuiltInLanguages.cpp
    Buffer.h
    Buffer.cpp
    Commands.h
    Commands.cpp
    DesktopTheme.h
    DesktopTheme.cpp
    Document.h
    Document.cpp
    EncodingList.h
    EncodingList.cpp
    FileProblems.h
    FileProblems.cpp
    FileSession.h
    FileSession.cpp
    Finder.h
    Finder.cpp
    FolderReplace.h
    FolderReplace.cpp
    FolderSearch.h
    FolderSearch.cpp
    Highlighter.h
    Highlighter.cpp
    Highlighting.h
    Highlighting.cpp
    Indentation.h
    Indentation.cpp
    IndentationList.h
    IndentationList.cpp
    Language.h
    Language.cpp
    LanguageServers.h
    LanguageServers.cpp
    Languages.h
    Languages.cpp
    Lexer.h
    Lexer.cpp
    Menu.h
    Menu.cpp
    PaletteList.h
    PaletteList.cpp
    Fonts.h
    Fonts.cpp
    Notices.h
    Notices.cpp
    Overview.h
    Overview.cpp
    PaneLayout.h
    PaneLayout.cpp
    PickerList.h
    PickerList.cpp
    ProblemList.h
    ProblemList.cpp
    QuickOpen.h
    QuickOpen.cpp
    RecentFolders.h
    RecentFolders.cpp
    SavedSession.h
    SavedSession.cpp
    ServerText.h
    ServerText.cpp
    SessionStore.h
    SessionStore.cpp
    Settings.h
    Settings.cpp
    Svg.h
    Svg.cpp
    TextDiff.h
    TextDiff.cpp
    TextState.h
    TextState.cpp
    Theme.h
    Theme.cpp
    Typing.h
    Typing.cpp
    UnsavedBackup.h
    UnsavedBackup.cpp
    UserFiles.h
    UserFiles.cpp
    Workspace.h
    Workspace.cpp
    WrappedText.h
    WrappedText.cpp
    Zoom.h
    Zoom.cpp)
target_link_libraries(osmium_document PUBLIC osmium_core osmium_buffer osmium_lsp osmium_project osmium_text osmium_ui)

add_library(osmium_editor STATIC
    AtlasTextures.h
    AtlasTextures.cpp
    ButtonImages.h
    ButtonImages.cpp
    FileTreeView.h
    FileTreeView.cpp
    FindBox.h
    FindBox.cpp
    LineCommands.h
    LineCommands.cpp
    MenuPopup.h
    MenuPopup.cpp
    NoticeView.h
    NoticeView.cpp
    PaneArea.h
    PaneArea.cpp
    PanelWidgets.h
    PanelWidgets.cpp
    Picker.h
    Picker.cpp
    ProblemsView.h
    ProblemsView.cpp
    SearchView.h
    SearchView.cpp
    StartScreen.h
    StartScreen.cpp
    StatusLine.h
    StatusLine.cpp
    TabBar.h
    TabBar.cpp
    TabDrag.h
    TabDrag.cpp
    TextButtons.h
    TextButtons.cpp
    TextField.h
    TextField.cpp
    TextPainter.h
    TextPainter.cpp
    TitleBar.h
    TitleBar.cpp
    TextView.h
    TextView.cpp
    TextViewInput.cpp
    TextViewOverview.cpp
    TextViewProblems.cpp)
target_link_libraries(osmium_editor PUBLIC osmium_document osmium_project osmium_platform osmium_text osmium_render osmium_ui)
