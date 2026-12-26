# Unit tests (spec §12.3): everything that runs without a window or a GPU.
add_executable(osmium_tests
    TestMain.cpp
    text/FontTests.cpp
    text/CoverageTests.cpp
    text/MsdfTests.cpp
    text/PolynomialTests.cpp
    text/TypefaceTests.cpp
    text/OverlapTests.cpp
    text/AtlasTests.cpp
    core/RefTests.cpp
    core/WorkerPoolTests.cpp
    core/Utf8Tests.cpp
    core/FileTests.cpp
    core/JsonTests.cpp
    core/FuzzyTests.cpp
    core/RegexTests.cpp
    buffer/EncodingTests.cpp
    buffer/RopeTests.cpp
    buffer/TextSearchTests.cpp
    editor/DocumentTests.cpp
    editor/BufferTests.cpp
    editor/TextDiffTests.cpp
    editor/TextStateTests.cpp
    editor/OverviewTests.cpp
    editor/PaneLayoutTests.cpp
    editor/WorkspaceTests.cpp
    editor/ZoomTests.cpp
    editor/EncodingListTests.cpp
    editor/IndentationTests.cpp
    editor/TypingTests.cpp
    editor/BracketTests.cpp
    editor/FileProblemsTests.cpp
    editor/FileSessionTests.cpp
    editor/FinderTests.cpp
    editor/FolderSearchTests.cpp
    editor/HighlighterTests.cpp
    editor/LanguageTests.cpp
    editor/LanguageServersTests.cpp
    editor/LexerTests.cpp
    editor/MenuTests.cpp
    editor/PaletteListTests.cpp
    editor/ProblemListTests.cpp
    editor/QuickOpenTests.cpp
    editor/RecentFoldersTests.cpp
    editor/ReferenceListTests.cpp
    editor/RenameTests.cpp
    editor/SettingsTests.cpp
    editor/SessionStoreTests.cpp
    editor/UnsavedBackupTests.cpp
    editor/CompletionTests.cpp
    editor/DefinitionListTests.cpp
    editor/DesktopThemeTests.cpp
    editor/HoverTextTests.cpp
    editor/PlaceHistoryTests.cpp
    editor/SuggestionTests.cpp
    editor/SvgTests.cpp
    project/CompileCommandsTests.cpp
    project/FileListTests.cpp
    project/FileSearchTests.cpp
    project/FolderWatcherTests.cpp
    project/IgnoreTests.cpp
    project/ProjectTests.cpp
    project/TrashTests.cpp
    platform/ProcessTests.cpp
    lsp/ClientTests.cpp
    lsp/ProtocolTests.cpp
    ui/LayoutTests.cpp
    ui/EventTests.cpp
    ui/OverlayTests.cpp
    ui/KeymapTests.cpp
    render/FramePacerTests.cpp
    render/QuadTests.cpp
    # These are plain CPU code; the rest of render needs a GPU.
    ${PROJECT_SOURCE_DIR}/src/render/FramePacer.cpp
    ${PROJECT_SOURCE_DIR}/src/render/Quad.cpp)
target_link_libraries(osmium_tests PRIVATE osmium_text osmium_buffer osmium_document osmium_project osmium_ui osmium_lsp osmium_platform doctest::doctest)
# Tests read the bundled assets straight from the source tree.
target_compile_definitions(osmium_tests PRIVATE "OSMIUM_ASSETS_DIR=\"${PROJECT_SOURCE_DIR}/assets\"")
# doctest saves time by not including <ostream>, but MSVC's string_view can't
# be printed without it.
if(MSVC)
    target_compile_definitions(osmium_tests PRIVATE DOCTEST_CONFIG_USE_STD_HEADERS)
endif()
# Started by the tests of processes and of the language server client.
add_executable(osmium_test_program platform/TestProgram.cpp)
target_link_libraries(osmium_test_program PRIVATE osmium_platform osmium_lsp)
add_dependencies(osmium_tests osmium_test_program)
target_compile_definitions(osmium_tests PRIVATE "OSMIUM_TEST_PROGRAM=\"$<TARGET_FILE:osmium_test_program>\"")
doctest_discover_tests(osmium_tests)
