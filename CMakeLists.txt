cmake_minimum_required(VERSION 3.25)

project(DesktopWidget VERSION 1.0.0 LANGUAGES C CXX)

enable_testing()

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(DW_BUILD_TESTS "Build automated tests" ON)
option(DW_BUILD_TEST_PLUGINS "Build deliberately failing/hanging test plugins" ON)
option(DW_STRICT_WARNINGS "Treat warnings in first-party code as errors" ON)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_compile_definitions(
  UNICODE
  _UNICODE
  WIN32_LEAN_AND_MEAN
  NOMINMAX
  _CRT_SECURE_NO_WARNINGS
  _WINSOCK_DEPRECATED_NO_WARNINGS
  WINVER=0x0A00
  _WIN32_WINNT=0x0A00
  NTDDI_VERSION=0x0A000000
)

function(dw_set_first_party_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus /EHsc)
    if(DW_STRICT_WARNINGS)
      target_compile_options(${target} PRIVATE /WX)
    endif()
  endif()
endfunction()

# ---------------------------------------------------------------------------
# Vendored cJSON 1.7.19 (MIT). Treated as third-party: warnings are not errors.
add_library(cjson STATIC third_party/cjson/cJSON.c)
target_include_directories(cjson PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cjson)
if(MSVC)
  target_compile_options(cjson PRIVATE /w)
endif()

# ---------------------------------------------------------------------------
set(DW_COMMON_SOURCES
  src/common/strings.cpp
  src/common/time_util.cpp
  src/common/log.cpp
  src/common/path.cpp
  src/common/json.cpp
  src/common/schema.cpp
  src/layout/grid.cpp
)

add_library(dw_common STATIC ${DW_COMMON_SOURCES})
target_include_directories(dw_common PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_sources(dw_common PRIVATE src/common/update/release_update.cpp)
target_link_libraries(dw_common PUBLIC cjson bcrypt winhttp shell32 crypt32 wintrust)
install(FILES installer/apply-update.ps1 DESTINATION resources)
dw_set_first_party_warnings(dw_common)

# ---------------------------------------------------------------------------
add_library(dw_i18n STATIC src/i18n/localization.cpp)
target_include_directories(dw_i18n PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
dw_set_first_party_warnings(dw_i18n)
target_link_libraries(dw_common PUBLIC dw_i18n)

add_library(dw_calendar STATIC
  src/calendar/calendar_model.cpp
  src/calendar/occurrence_rule.cpp
)
target_include_directories(dw_calendar PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
dw_set_first_party_warnings(dw_calendar)

add_library(dw_content STATIC
  src/content/content_store.cpp
  src/content/calendar_content.cpp
  src/content/content_store_events.cpp
  src/content/agenda_query.cpp
  src/content/note_model.cpp
  src/content/note_assets.cpp
)
target_include_directories(dw_content PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(dw_content PUBLIC dw_common dw_calendar)
dw_set_first_party_warnings(dw_content)

add_library(dw_config STATIC src/config/config.cpp src/config/settings.cpp)
target_include_directories(dw_config PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(dw_config PUBLIC dw_common dw_i18n dw_calendar)
dw_set_first_party_warnings(dw_config)

add_library(dw_scene STATIC src/scene/scene.cpp)
target_include_directories(dw_scene PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(dw_scene PUBLIC dw_common)
dw_set_first_party_warnings(dw_scene)

add_library(dw_ipc STATIC
  src/ipc/frame.cpp
  src/ipc/pipe.cpp
)
target_include_directories(dw_ipc PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(dw_ipc PUBLIC dw_common)
dw_set_first_party_warnings(dw_ipc)

# 独立编译用户态库，嵌入签名模块，不部署内核驱动。
add_library(PawnIOLib SHARED third_party/pawnio/PawnIOLib.cpp third_party/pawnio/sensors.rc)
target_include_directories(PawnIOLib PRIVATE third_party/pawnio)
target_compile_definitions(PawnIOLib PRIVATE PAWNIO_NAME="PawnIO")
target_compile_options(PawnIOLib PRIVATE /UWIN32_LEAN_AND_MEAN)
target_link_libraries(PawnIOLib PRIVATE ntdll)
set_target_properties(PawnIOLib PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")
add_library(dw_data STATIC src/data/data.cpp src/data/history.cpp src/data/weather.cpp)
add_dependencies(dw_data PawnIOLib)
target_include_directories(dw_data PRIVATE third_party/pawnio)
target_include_directories(dw_data PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(dw_data PUBLIC dw_common pdh psapi iphlpapi ws2_32 winhttp dxgi advapi32 wbemuuid ole32 oleaut32 setupapi)
dw_set_first_party_warnings(dw_data)

# 共用几何库：场景绘制与管理界面都使用同一组贝塞尔圆角路径。
add_library(dw_geometry STATIC src/geometry/geometry.cpp src/geometry/svg_icons.cpp)
target_include_directories(dw_geometry PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(dw_geometry PUBLIC d2d1 gdiplus)
dw_set_first_party_warnings(dw_geometry)

# 只在构建时编译着色器。头文件供所有宿主共用，字节码供发行阶段逐字节核验。
set(DW_KITS "[HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows Kits\\Installed Roots;KitsRoot10]")
get_filename_component(DW_KITS_ROOT "${DW_KITS}" ABSOLUTE)
set(DW_SDK "${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}")
find_program(DW_FXC fxc HINTS "${DW_KITS_ROOT}/bin/${DW_SDK}/x64" REQUIRED)
set(DW_GLASS "${CMAKE_CURRENT_BINARY_DIR}/liquid_glass")
add_custom_command(OUTPUT "${DW_GLASS}.h.inc" "${DW_GLASS}.cso"
  COMMAND "${DW_FXC}" /nologo /O3 /T ps_5_0 /E GlassMain /Vn gPaneGlass
          /I "${DW_KITS_ROOT}/Include/${DW_SDK}/um"
          /Fh "${DW_GLASS}.h.inc" /Fo "${DW_GLASS}.cso"
          "${CMAKE_CURRENT_SOURCE_DIR}/src/gfx/liquid_glass.hlsl"
  DEPENDS src/gfx/liquid_glass.hlsl VERBATIM)

add_library(dw_gfx STATIC
  "${DW_GLASS}.h.inc"
  src/gfx/render_device.cpp
  src/gfx/surface.cpp
  src/gfx/scene_painter.cpp
  src/gfx/image_decode.cpp
  src/gfx/image_asset.cpp
  src/gfx/host_image_cache.cpp
  src/gfx/liquid_glass.cpp
  src/gfx/liquid_glass_effect.cpp
  src/gfx/wallpaper.cpp
  src/gfx/wallpaper_source.cpp
  src/gfx/wallpaper_host.cpp
  src/gfx/window_capture.cpp
)
target_include_directories(dw_gfx PRIVATE ${CMAKE_CURRENT_BINARY_DIR} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(dw_gfx PUBLIC
  dw_i18n
  dw_common
  dw_scene
  dw_geometry
  d3d11
  dxgi
  d2d1
  dcomp
  dwrite
  windowscodecs
  ole32
  shcore
  dxguid
  runtimeobject
  windowsapp
)
dw_set_first_party_warnings(dw_gfx)

# 界面基础层：类型化 token、贝塞尔几何、D2D 绘制、控件、窗口外壳。
# 依赖 dw_common 和 dw_gfx；不包含业务状态，也不直接读写配置文件。
add_library(dw_ui STATIC
  src/ui/types.cpp
  src/ui/tokens.cpp
  src/ui/ui_standard.cpp
  src/ui/workspace_tokens.cpp
  src/ui/workspace_layout.cpp
  src/ui/layout_snapshot.cpp
  src/ui/theme.cpp
  src/ui/accessibility.cpp
  src/ui/canvas.cpp
  src/ui/controls.cpp
  src/ui/menu.cpp
  src/ui/chrome.cpp
  src/ui/window.cpp
  src/ui/secondary_panel_window.cpp
)
target_include_directories(dw_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(dw_ui PUBLIC
  shcore
  dw_i18n
  dw_common
  dw_geometry
  dw_gfx
  d2d1
  dwrite
  dwmapi
  windowscodecs
  oleacc
  oleaut32
  user32
  gdi32
)
dw_set_first_party_warnings(dw_ui)

# 编辑器模型：文档校验/保存、稳定节点 ID、脏状态签名、布局几何和尺寸档位。
# 不依赖窗口和 D2D 目标，可在单元测试中直接驱动。
add_library(dw_editor STATIC
  src/editor/editor_document.cpp
  src/editor/editor_layout.cpp
)
target_include_directories(dw_editor PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(dw_editor PUBLIC dw_common dw_scene dw_config)
dw_set_first_party_warnings(dw_editor)

# 运行期活动策略：渲染、轮询与绝对期限分离；不依赖窗口或渲染后端。
add_library(dw_runtime STATIC
  src/runtime/activity_policy.cpp
  src/runtime/panel_service.cpp
  src/runtime/time_session.cpp
  src/runtime/clock_rules.cpp
)
target_include_directories(dw_runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
# 0.9.8：会话与时钟规则使用 dw_common 的时间工具与 dw_calendar 的日期类型。
target_link_libraries(dw_runtime PUBLIC dw_common dw_calendar)
dw_set_first_party_warnings(dw_runtime)

add_library(dw_plugin_protocol STATIC src/plugin/messages.cpp)
target_include_directories(dw_plugin_protocol PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(dw_plugin_protocol PUBLIC dw_common)
dw_set_first_party_warnings(dw_plugin_protocol)

add_library(dw_plugin_host STATIC
  src/plugin/catalog.cpp
  src/plugin/supervisor.cpp
)
target_include_directories(dw_plugin_host PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(dw_plugin_host PUBLIC
  dw_common
  dw_scene
  dw_ipc
  dw_plugin_protocol
  advapi32
)
dw_set_first_party_warnings(dw_plugin_host)

add_executable(plugin_worker src/plugin/worker_main.cpp)
target_include_directories(plugin_worker PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(plugin_worker PRIVATE
  dw_common
  dw_scene
  dw_ipc
  dw_plugin_protocol
)
dw_set_first_party_warnings(plugin_worker)

set(DW_RUNTIME_DIR "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")
file(GENERATE OUTPUT "${DW_RUNTIME_DIR}/resources/language.ini" INPUT "${CMAKE_CURRENT_SOURCE_DIR}/resources/language.ini")

set(DW_PLUGIN_DIR "${CMAKE_BINARY_DIR}/bin/$<CONFIG>/plugins")
set_target_properties(plugin_worker PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${DW_RUNTIME_DIR}")

function(dw_add_plugin target source language)
  add_library(${target} SHARED ${source})
  target_compile_definitions(${target} PRIVATE WIDGET_PLUGIN_BUILD)
  target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  set_target_properties(${target} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${DW_PLUGIN_DIR}/${target}"
    PREFIX ""
  )
  get_filename_component(plugin_source_dir "${CMAKE_CURRENT_SOURCE_DIR}/${source}" DIRECTORY)
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${plugin_source_dir}/plugin.json" "$<TARGET_FILE_DIR:${target}>/plugin.json"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${plugin_source_dir}/settings.schema.json" "$<TARGET_FILE_DIR:${target}>/settings.schema.json"
  )
  target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
  if(DW_STRICT_WARNINGS)
    target_compile_options(${target} PRIVATE /WX)
  endif()
  if(language STREQUAL "CXX")
    target_compile_options(${target} PRIVATE /EHsc /Zc:__cplusplus)
  endif()
endfunction()

dw_add_plugin(sample_rect plugins/sample_rect/sample_rect.c C)
dw_add_plugin(sample_cpp plugins/sample_cpp/sample_cpp.cpp CXX)

if(DW_BUILD_TEST_PLUGINS)
  dw_add_plugin(bad_major plugins/bad_major/bad_major.c C)
  dw_add_plugin(bad_size plugins/bad_size/bad_size.c C)
  dw_add_plugin(crash_dllmain plugins/crash_dllmain/crash_dllmain.c C)
  dw_add_plugin(hang_dllmain plugins/hang_dllmain/hang_dllmain.c C)
  dw_add_plugin(crash_render plugins/crash_render/crash_render.c C)
  dw_add_plugin(bad_scene plugins/bad_scene/bad_scene.c C)
  dw_add_plugin(flood plugins/flood/flood.c C)
endif()

execute_process(
  COMMAND git -C "${CMAKE_CURRENT_SOURCE_DIR}" rev-parse --short HEAD
  OUTPUT_VARIABLE DW_GIT_COMMIT
  OUTPUT_STRIP_TRAILING_WHITESPACE
  ERROR_QUIET
)
if(NOT DW_GIT_COMMIT)
  set(DW_GIT_COMMIT "unknown")
endif()

add_library(dw_widget_scene STATIC
  src/widget/widget_metrics.cpp
  src/widget/atlas/atlas.cpp
  src/widget/scene_builder.cpp
  src/widget/registry.cpp
  src/widget/widget_ui.cpp
  src/widget/widget_settings.cpp
  src/widget/cards/widgets_time.cpp
  src/widget/cards/widgets_productivity.cpp
  src/widget/cards/widgets_system.cpp
  src/widget/cards/widgets_tools.cpp
  src/widget/cards/widgets_games.cpp
  src/widget/cards/widgets_containers.cpp
)
target_include_directories(dw_widget_scene PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(dw_widget_scene PUBLIC dw_common dw_config dw_content dw_data dw_ui dw_gfx dw_scene dw_i18n winhttp crypt32)
dw_set_first_party_warnings(dw_widget_scene)

add_library(dw_workspaces STATIC
  src/workspace/atlas_panel.cpp
  src/workspace/schedule/todo_panel.cpp
  src/workspace/weather/weather_panel.cpp
  src/workspace/shared/input_dialog.cpp
  src/workspace/chat_window.cpp
  src/workspace/notes/markdown_rtf.cpp
  src/workspace/tools/color_picker.cpp
  src/workspace/schedule/calendar_window.cpp
  src/workspace/schedule/todo_window.cpp
  src/workspace/notes/notes_window.cpp
  src/workspace/clock/clock_window.cpp
  src/workspace/tools/monitor_window.cpp
  src/workspace/tools/calculator_window.cpp
  src/workspace/clock/clock_map.cpp
)
target_include_directories(dw_workspaces PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(dw_workspaces PUBLIC dw_widget_scene dw_runtime dw_ui dw_data dw_config dw_content)
dw_set_first_party_warnings(dw_workspaces)

add_library(dw_app STATIC
  src/app/config_writer.cpp
  src/app/organizer/organizer_ui.cpp
  src/app/desktop/window_factory.cpp
  src/app/desktop/scene_coordinator.cpp
  src/app/app.cpp
  src/app/desktop/widget_placement.cpp
  src/app/ai/chat_actions.cpp
  src/app/desktop/schemes.cpp
  src/app/actions/content_actions.cpp
  src/app/actions/widget_actions.cpp
  src/app/actions/system_actions.cpp
  src/app/actions/menus.cpp
  src/app/manager/management_paint.cpp
  src/app/manager/desktop_properties.cpp
  src/app/manager/preferences.cpp
  src/app/system_subscriptions.cpp
  src/app/workspaces.cpp
  src/app/desktop/layout_service.cpp
  src/app/manager/management_window.cpp
  src/app/manager/management_pages.cpp
  src/app/editor/editor_shell.cpp
  src/app/editor/note_editor.cpp
  src/app/desktop/tray.cpp
  src/window/widget_window.cpp
  src/window/monitor.cpp
  src/desktop/desktop_layer.cpp
  src/ai/ai_service.cpp
  src/app/ai/ai_chat_input.cpp
  src/app/actions/object_router.cpp
  src/system/system_services.cpp
)
target_include_directories(dw_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" DW_DISPLAY_VERSION LIMIT_COUNT 1)
target_compile_definitions(dw_app PRIVATE
  DW_VERSION="${DW_DISPLAY_VERSION}"
  DW_GIT_COMMIT="${DW_GIT_COMMIT}"
  DW_BUILD_TYPE="$<CONFIG>"
)
target_link_libraries(dw_app PUBLIC
  dw_workspaces
  dw_common
  dw_config
  dw_content
  dw_calendar
  dw_i18n
  dw_editor
  dw_runtime
  dw_data
  dw_gfx
  dw_ui
  dw_ipc
  dw_plugin_host
  dw_scene
  d3d11
  dxgi
  d2d1
  dcomp
  dwrite
  windowscodecs
  shcore
  shell32
  shlwapi
  user32
  gdi32
  advapi32
  dbghelp
  ole32
  oleaut32
  comctl32
  comdlg32
  imm32
  wtsapi32
  winhttp
  ws2_32
  normaliz
  mmdevapi
  windowsapp
  uuid
  wbemuuid
  oleaut32
)
dw_set_first_party_warnings(dw_app)

# 视觉规范样张工具：不安装到发行包，只用于生成验收截图。
add_executable(dw_ui_gallery tools/ui_gallery.cpp)
target_include_directories(dw_ui_gallery PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(dw_ui_gallery PRIVATE
  dw_ui
  dw_geometry
  d2d1
  dwrite
  windowscodecs
  ole32
)
set_target_properties(dw_ui_gallery PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${DW_RUNTIME_DIR}")
dw_set_first_party_warnings(dw_ui_gallery)
add_custom_command(TARGET dw_ui_gallery POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:dw_ui_gallery>/resources"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/design_tokens.json"
    "$<TARGET_FILE_DIR:dw_ui_gallery>/resources/design_tokens.json"
)

# 可控动态壁纸源：只用于验收动态壁纸抓取链路，不安装到发行包。
add_executable(dw_live_wallpaper_probe tools/live_wallpaper_probe.cpp)
target_include_directories(dw_live_wallpaper_probe PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(dw_live_wallpaper_probe PRIVATE dw_gfx user32 gdi32)
set_target_properties(dw_live_wallpaper_probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${DW_RUNTIME_DIR}")
dw_set_first_party_warnings(dw_live_wallpaper_probe)

# 从同一版本文件生成 Windows 属性，避免安装包名称和 EXE 版本分离。
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
set(DW_BUILD_NUMBER 0)
if(DW_DISPLAY_VERSION MATCHES "-build0*([0-9]+)$")
  set(DW_BUILD_NUMBER "${CMAKE_MATCH_1}")
endif()
configure_file(resources/version.h.in "${CMAKE_CURRENT_BINARY_DIR}/widget_version.h" @ONLY)
add_executable(desktop_widget WIN32
  src/app/main.cpp
  resources/app.rc
)
target_include_directories(desktop_widget PRIVATE
  ${CMAKE_CURRENT_BINARY_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(desktop_widget PRIVATE dw_app)
set_target_properties(desktop_widget PROPERTIES OUTPUT_NAME "panebloom" RUNTIME_OUTPUT_DIRECTORY "${DW_RUNTIME_DIR}")
# 运行期只读取一次类型化视觉参数；资源随程序目录分发，不依赖源码树。
add_custom_command(TARGET desktop_widget POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:desktop_widget>/resources"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/design_tokens.json"
    "$<TARGET_FILE_DIR:desktop_widget>/resources/design_tokens.json"
)
if(MSVC)
  # The RT_MANIFEST resource in resources/app.rc is authoritative; suppress the
  # linker-generated manifest to avoid a duplicate resource.
  target_link_options(desktop_widget PRIVATE /MANIFEST:NO)
endif()
dw_set_first_party_warnings(desktop_widget)

if(DW_BUILD_TESTS)
  # 测试宿主复用生产库，仅重编含测试入口的三个编译单元，不安装。
  add_executable(dw_acceptance_host WIN32 src/app/main.cpp src/app/app.cpp
    src/app/manager/management_window.cpp src/app/editor/editor_shell.cpp resources/app.rc)
  target_include_directories(dw_acceptance_host PRIVATE tests ${CMAKE_CURRENT_BINARY_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_compile_definitions(dw_acceptance_host PRIVATE DW_ACCEPTANCE_HOST
    DW_VERSION="${DW_DISPLAY_VERSION}" DW_GIT_COMMIT="${DW_GIT_COMMIT}" DW_BUILD_TYPE="$<CONFIG>")
  target_link_libraries(dw_acceptance_host PRIVATE dw_app)
  set_target_properties(dw_acceptance_host PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${DW_RUNTIME_DIR}")
  if(MSVC)
    target_link_options(dw_acceptance_host PRIVATE /MANIFEST:NO)
  endif()
  dw_set_first_party_warnings(dw_acceptance_host)
  add_executable(dw_card_gallery EXCLUDE_FROM_ALL tools/card_gallery.cpp)
  target_link_libraries(dw_card_gallery PRIVATE dw_app)
  set_target_properties(dw_card_gallery PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${DW_RUNTIME_DIR}")
  dw_set_first_party_warnings(dw_card_gallery)
  add_library(dw_test_support STATIC tests/support/test_harness.cpp)
  target_include_directories(dw_test_support PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  target_link_libraries(dw_test_support PUBLIC dw_common)
  dw_set_first_party_warnings(dw_test_support)

  add_executable(dw_unit_tests
    tests/unit/main.cpp
    tests/unit/test_json.cpp
    tests/unit/test_schema.cpp
    tests/unit/test_config.cpp
    tests/unit/test_scene.cpp
    tests/unit/test_ipc.cpp
    tests/unit/test_path.cpp
    tests/unit/test_data.cpp
    tests/unit/test_abi.cpp
    tests/unit/test_calendar.cpp
    tests/unit/test_content.cpp
    tests/unit/test_i18n.cpp
    tests/unit/test_release_update.cpp
    tests/unit/test_settings.cpp
    tests/unit/test_widget_models.cpp
    tests/unit/test_editor_model.cpp
    tests/unit/test_activity_policy.cpp
    tests/unit/test_data_service.cpp
    tests/unit/test_panel_service.cpp
    tests/unit/test_weather.cpp
    tests/unit/test_grid.cpp
    tests/unit/test_widget_metrics.cpp
    tests/unit/test_widget_settings.cpp
    tests/unit/test_ai_http.cpp
    tests/unit/test_system_services.cpp
  )
  target_link_libraries(dw_unit_tests PRIVATE
    dw_test_support
    dw_app
    dw_editor
    dw_runtime
    dw_gfx
    dw_config
    dw_calendar
    dw_content
    dw_i18n
    dw_data
    dw_ipc
    dw_scene
    winhttp
    advapi32
  )
  target_include_directories(dw_unit_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  set_target_properties(dw_unit_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${DW_RUNTIME_DIR}")
  dw_set_first_party_warnings(dw_unit_tests)
  add_test(NAME unit COMMAND dw_unit_tests
    --repo "${CMAKE_CURRENT_SOURCE_DIR}"
    --build "${CMAKE_BINARY_DIR}"
    --bin "${CMAKE_BINARY_DIR}/bin/$<CONFIG>"
    --work "${CMAKE_BINARY_DIR}/test-work/$<CONFIG>/unit"
    --json "${CMAKE_BINARY_DIR}/test-work/$<CONFIG>/unit-results.json")

  add_executable(dw_supervisor_tests
    tests/integration/main.cpp
    tests/integration/supervisor_tests.cpp
  )
  target_include_directories(dw_supervisor_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  target_link_libraries(dw_supervisor_tests PRIVATE
    dw_test_support
    dw_plugin_host
    dw_ipc
    dw_scene
    advapi32
  )
  set_target_properties(dw_supervisor_tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${DW_RUNTIME_DIR}")
  dw_set_first_party_warnings(dw_supervisor_tests)
  add_test(NAME supervisor COMMAND dw_supervisor_tests
    --repo "${CMAKE_CURRENT_SOURCE_DIR}"
    --build "${CMAKE_BINARY_DIR}"
    --bin "${CMAKE_BINARY_DIR}/bin/$<CONFIG>"
    --work "${CMAKE_BINARY_DIR}/test-work/$<CONFIG>/supervisor"
    --json "${CMAKE_BINARY_DIR}/test-work/$<CONFIG>/supervisor-results.json")
  set_tests_properties(supervisor PROPERTIES TIMEOUT 180)

  add_executable(dw_gfx_tests
    tests/gfx/main.cpp
    tests/gfx/gfx_tests.cpp
  )
  target_include_directories(dw_gfx_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  target_link_libraries(dw_gfx_tests PRIVATE
    dw_test_support
    dw_gfx
    dw_scene
    d3d11
    dxgi
    d2d1
    dcomp
    dwrite
    windowscodecs
    ole32
  )
  set_target_properties(dw_gfx_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${DW_RUNTIME_DIR}")
  dw_set_first_party_warnings(dw_gfx_tests)
  add_test(NAME gfx COMMAND dw_gfx_tests
    --repo "${CMAKE_CURRENT_SOURCE_DIR}"
    --build "${CMAKE_BINARY_DIR}"
    --bin "${CMAKE_BINARY_DIR}/bin/$<CONFIG>"
    --work "${CMAKE_BINARY_DIR}/test-work/$<CONFIG>/gfx"
    --json "${CMAKE_BINARY_DIR}/test-work/$<CONFIG>/gfx-results.json")
  set_tests_properties(gfx PROPERTIES TIMEOUT 120)

  add_executable(input_probe tests/input/input_probe.cpp)
  target_link_libraries(input_probe PRIVATE user32 gdi32)
  set_target_properties(input_probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${DW_RUNTIME_DIR}")
  dw_set_first_party_warnings(input_probe)

  add_executable(dw_input_tests
    tests/input/main.cpp
    tests/input/input_tests.cpp
  )
  target_include_directories(dw_input_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  target_link_libraries(dw_input_tests PRIVATE
    dw_test_support
    user32
    gdi32
  )
  add_dependencies(dw_input_tests dw_acceptance_host desktop_widget input_probe)
  set_target_properties(dw_input_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${DW_RUNTIME_DIR}")
  dw_set_first_party_warnings(dw_input_tests)
  add_test(NAME input COMMAND dw_input_tests
    --repo "${CMAKE_CURRENT_SOURCE_DIR}"
    --build "${CMAKE_BINARY_DIR}"
    --bin "${CMAKE_BINARY_DIR}/bin/$<CONFIG>"
    --work "${CMAKE_BINARY_DIR}/test-work/$<CONFIG>/input"
    --json "${CMAKE_BINARY_DIR}/test-work/$<CONFIG>/input-results.json")
  set_tests_properties(input PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)

  add_executable(dw_ui_tests
    tests/ui/main.cpp
    tests/ui/ui_tests.cpp
  )
  target_include_directories(dw_ui_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  target_link_libraries(dw_ui_tests PRIVATE
    dw_app
    dw_test_support
    dw_ui
    dw_geometry
    d2d1
    dwrite
  )
  set_target_properties(dw_ui_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${DW_RUNTIME_DIR}")
  dw_set_first_party_warnings(dw_ui_tests)
  add_test(NAME ui COMMAND dw_ui_tests
    --repo "${CMAKE_CURRENT_SOURCE_DIR}"
    --build "${CMAKE_BINARY_DIR}"
    --bin "${CMAKE_BINARY_DIR}/bin/$<CONFIG>"
    --work "${CMAKE_BINARY_DIR}/test-work/$<CONFIG>/ui"
    --json "${CMAKE_BINARY_DIR}/test-work/$<CONFIG>/ui-results.json")
  set_tests_properties(ui PROPERTIES TIMEOUT 60)

  add_executable(dw_app_tests
    tests/gui/main.cpp
    tests/gui/app_tests.cpp
  )
  target_include_directories(dw_app_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  target_link_libraries(dw_app_tests PRIVATE
    dw_test_support
    user32
  )
  set_target_properties(dw_app_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${DW_RUNTIME_DIR}")
  dw_set_first_party_warnings(dw_app_tests)
  add_test(NAME app COMMAND dw_app_tests
    --repo "${CMAKE_CURRENT_SOURCE_DIR}"
    --build "${CMAKE_BINARY_DIR}"
    --bin "${CMAKE_BINARY_DIR}/bin/$<CONFIG>"
    --work "${CMAKE_BINARY_DIR}/test-work/$<CONFIG>/app"
    --json "${CMAKE_BINARY_DIR}/test-work/$<CONFIG>/app-results.json")
  set_tests_properties(app PROPERTIES TIMEOUT 180)
endif()

# ---------------------------------------------------------------------------
# Install / staging whitelist. Never zip a build directory directly.
if(DW_BUILD_TESTS)
  add_executable(dw_organizer_smoke tests/organizer_smoke.cpp)
  target_link_libraries(dw_organizer_smoke PRIVATE dw_common)
  dw_set_first_party_warnings(dw_organizer_smoke)
  add_test(NAME organizer COMMAND dw_organizer_smoke)
endif()
add_executable(dw_offline_smoke tests/offline_smoke.cpp)
target_include_directories(dw_offline_smoke PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
set_target_properties(dw_offline_smoke PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${DW_RUNTIME_DIR}")
dw_set_first_party_warnings(dw_offline_smoke)

add_executable(panebloom_login src/app/profile/login_service.cpp)
target_link_libraries(panebloom_login PRIVATE advapi32 wtsapi32 userenv)
set_target_properties(panebloom_login PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${DW_RUNTIME_DIR}")
dw_set_first_party_warnings(panebloom_login)
install(TARGETS desktop_widget plugin_worker panebloom_login PawnIOLib RUNTIME DESTINATION .)
install(FILES third_party/pawnio/COPYING DESTINATION licenses/PawnIO RENAME LICENSE)
install(FILES third_party/pawnio/NOTICE.md DESTINATION licenses/PawnIO RENAME THIRD_PARTY_NOTICES.md)
install(TARGETS sample_rect RUNTIME DESTINATION plugins/sample_rect)
install(TARGETS sample_cpp RUNTIME DESTINATION plugins/sample_cpp)
install(FILES
  plugins/sample_rect/plugin.json
  plugins/sample_rect/settings.schema.json
  DESTINATION plugins/sample_rect
)
install(FILES
  plugins/sample_cpp/plugin.json
  plugins/sample_cpp/settings.schema.json
  DESTINATION plugins/sample_cpp
)
install(DIRECTORY config/ DESTINATION config FILES_MATCHING PATTERN "*.json")
install(FILES resources/language.ini resources/design_tokens.json DESTINATION resources)
install(DIRECTORY schemas/ DESTINATION schemas)
install(FILES
  LICENSE
  THIRD_PARTY_NOTICES.md
  DESTINATION licenses
)
install(FILES third_party/cjson/LICENSE DESTINATION licenses/cjson)

