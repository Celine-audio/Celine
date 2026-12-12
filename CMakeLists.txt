cmake_minimum_required(VERSION 3.25)

# The shared CMake modules live in /cmake, which is a submodule.
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include (PamplejuceVersion)
include (CPM)
include(PamplejuceMacOS)

# Raised from the 10.14 the shared cmake module asks for. This is following the release of macOS 27 Golden Gate
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Support macOS down to Big Sur" FORCE)
include(JUCEDefaults)

# The internal name: the build target, the artefacts folder and the SharedCode
# library are all named after it, and nobody else ever sees it.
#
# It cannot have spaces, and it has to be plain ASCII -- CMake target names are
# limited to [A-Za-z0-9_.+-], so an accent here fails the configure outright
# with "The target name is reserved or not valid". The accent belongs in
# PRODUCT_NAME below, which is the name hosts display.
set(PROJECT_NAME "Celine")

set(PRODUCT_NAME "Celine")

set(COMPANY_NAME "Celine Audio")

# The macOS bundle identifier, and the CLAP id. ASCII only.
set(BUNDLE_ID "com.celineaudio.Celine")

# AU is only built on macOS -- JUCE skips it elsewhere -- so the same list works
# on every platform. LV2 is what Linux hosts (Ardour, Carla, Reaper) want. AAX is
# built on macOS and Windows only, and needs a PACE signature applied with Avid's
# wraptool before a shipping Pro Tools will list it -- an unwrapped build loads in a
# Pro Tools Developer build and nowhere else.
set(FORMATS AAX AU VST3 LV2 Standalone)

# Force JUCE to work with sccache
# instruct MSVC to embed debug info (/Z7) instead of emitting a .pdb
set(CMAKE_POLICY_DEFAULT_CMP0141        NEW      CACHE STRING "" FORCE)
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT Embedded CACHE STRING "" FORCE)

project(${PROJECT_NAME} VERSION ${CURRENT_VERSION})

# After project(), so the compiler is known.
include(PamplejuceLog)


# JUCE and the CLAP wrapper are submodules: `git submodule update --init
# --recursive` once after cloning. CI does it as part of actions/checkout.
#
# JUCE is Celine's own fork (github.com/Celine-audio/JUCE). The submodule is what CI
# and a release build against; to work on the fork, point CELINE_JUCE_DIR at a
# checkout beside the plugins instead, as CELINE_UI_DIR does for the house kit below.
set(CELINE_JUCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/JUCE" CACHE PATH "The JUCE checkout to build against")

if (NOT EXISTS "${CELINE_JUCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "JUCE not found at ${CELINE_JUCE_DIR}. "
                        "Run: git submodule update --init --recursive")
endif ()

# The binary directory is named, because a checkout outside this tree has no
# default one -- and named JUCE, so a build against the submodule is laid out
# exactly as it always was.
add_subdirectory("${CELINE_JUCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/JUCE")
add_subdirectory(modules/clap-juce-extensions EXCLUDE_FROM_ALL)

# See `docs/CMake API.md` in the JUCE repo for all config options
juce_add_plugin("${PROJECT_NAME}"
        # Icons for the standalone app
        ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/packaging/icon.png"

        COMPANY_NAME "${COMPANY_NAME}"
        BUNDLE_ID "${BUNDLE_ID}"

        # On MacOS, plugin is copied to /Users/yourname/Library/Audio/Plug-Ins/
        COPY_PLUGIN_AFTER_BUILD FALSE

        # The standalone build opens an audio *input*, and since macOS 10.14 an
        # app that does that without NSMicrophoneUsageDescription in its
        # Info.plist is handed a stream of silence -- no error, no prompt, just
        # a dead input. This is what puts the key there and makes macOS ask.
        # Hosted formats don't need it: the host owns the input device.
        MICROPHONE_PERMISSION_ENABLED TRUE
        MICROPHONE_PERMISSION_TEXT "Céline needs your audio input so it can run it through the circuit you have drawn."

        # The Standalone opens circuit files: macOS lists it as their app, so a
        # double-clicked .celsch opens in it (source/StandaloneApp.cpp loads it), and
        # Finder shows them as "Céline circuit" with their own icon
        # (packaging/document.icns). Declared here rather than with
        # DOCUMENT_EXTENSIONS, which can only give a file the app's own icon. The type
        # is com.celineaudio.celsch, as Céline Designer declares it, so
        # the two apps name one kind of file. JUCE writes every format's plist from
        # this; only the app's is read for it.
        PLIST_TO_MERGE "<plist><dict>
            <key>CFBundleDocumentTypes</key>
            <array><dict>
                <key>CFBundleTypeName</key><string>Céline circuit</string>
                <key>CFBundleTypeRole</key><string>Editor</string>
                <key>LSHandlerRank</key><string>Owner</string>
                <key>CFBundleTypeIconFile</key><string>document</string>
                <key>LSItemContentTypes</key><array><string>com.celineaudio.celsch</string></array>
                <key>CFBundleTypeExtensions</key><array><string>celsch</string></array>
            </dict></array>
            <key>UTExportedTypeDeclarations</key>
            <array><dict>
                <key>UTTypeIdentifier</key><string>com.celineaudio.celsch</string>
                <key>UTTypeDescription</key><string>Céline circuit</string>
                <key>UTTypeIconFile</key><string>document</string>
                <key>UTTypeConformsTo</key><array><string>public.xml</string><string>public.data</string></array>
                <key>UTTypeTagSpecification</key>
                <dict><key>public.filename-extension</key><array><string>celsch</string></array></dict>
            </dict></array>
        </dict></plist>"

        # Four characters each, first one upper case -- AU requires it.
        # Changing either makes hosts treat this as a different plugin.
        PLUGIN_MANUFACTURER_CODE Celi
        PLUGIN_CODE CEN1

        # LV2 identifies plugins by URI rather than by a four-character code, and
        # JUCE refuses to configure the LV2 target without one. It never has to
        # resolve; it just has to be unique and stable, because changing it makes
        # every host treat this as a different plugin.
        LV2URI "https://github.com/Celine-audio/Celine"

        # Which shelf each host files this on. Left unset every one of them defaults to
        # its "uncategorised" heading, which is not neutral -- it is its own drawer, and
        # a plugin in it is one nobody browsing the category they expect will find.
        #
        # Distortion here, unlike GALLERY's Filter: this runs audio through valve and
        # diode stages solved as a real circuit, so nonlinearity is the entire point.
        # AAX has no distortion heading, and Harmonic is the one amp and distortion
        # emulations sit under there.
        VST3_CATEGORIES Fx Distortion
        AAX_CATEGORY Harmonic
        LV2_PLUGIN_CLASS DistortionPlugin

        FORMATS "${FORMATS}"

        # Linux only: without curl, JUCE's Linux networking speaks plain http, and the
        # update check is https.
        NEEDS_CURL TRUE

        PRODUCT_NAME "${PRODUCT_NAME}")

# Lets the plugin targets and the Tests target share our code without running
# into ODR violations.
add_library(SharedCode INTERFACE)

# audio-effect has to stay first -- clap-juce-extensions reads the head of this list to
# decide what kind of plugin it is building. What follows is the shelf a host files it
# on, and then the layouts it actually handles: both, since it takes mono in and mono
# out as readily as stereo.
clap_juce_extensions_plugin(TARGET "${PROJECT_NAME}"
        CLAP_ID "${BUNDLE_ID}"
        CLAP_FEATURES audio-effect distortion mono stereo)

# The Standalone's app is Céline's own (source/StandaloneApp.cpp): JUCE's, plus loading
# the circuit file the system hands it. PUBLIC, so the Standalone target, which builds
# JUCE's entry point, sees it too.
target_compile_definitions("${PROJECT_NAME}" PUBLIC JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=1)

# The circuit file's icon, which the plist above names, in the app's Resources.
if (APPLE AND TARGET "${PROJECT_NAME}_Standalone")
    set(DocumentIcon "${CMAKE_CURRENT_SOURCE_DIR}/packaging/document.icns")
    target_sources("${PROJECT_NAME}_Standalone" PRIVATE "${DocumentIcon}")
    set_source_files_properties("${DocumentIcon}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
endif ()

# Fast math, C++23 and a few other target defaults.
include(SharedCodeDefaults)

# ...but fast math on Windows only. On macOS and Linux Release is JUCE's -O3
# (juce_recommended_config_flags) and the system's libm, which is already fast
# there, so the template's -Ofast is taken back out. It never did anything in
# Release anyway: JUCE's -O3 comes after it on the command line, and a later -O
# level turns off the fast math -Ofast implies. RelWithDebInfo, which JUCE gives
# no -O3, did have it. Fast math also lets the compiler assume no NaN or infinity
# ever occurs, which deletes std::isfinite guards (CelineEngine's
# Components/Finite.h). The template lives in another repository (cmake/), so it
# is filtered here rather than edited there.
if (NOT MSVC)
    get_target_property(SharedCodeOptions SharedCode INTERFACE_COMPILE_OPTIONS)
    list(FILTER SharedCodeOptions EXCLUDE REGEX "-Ofast")
    set_target_properties(SharedCode PROPERTIES INTERFACE_COMPILE_OPTIONS "${SharedCodeOptions}")
endif ()

# Globbed with CONFIGURE_DEPENDS, so a new file in source/ is picked up without
# editing this list.
file(GLOB_RECURSE SourceFiles CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/source/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/source/*.h")
target_sources(SharedCode INTERFACE ${SourceFiles})

# The house interface lives in its own repository, github.com/Celine-audio/CelineUI,
# shared by every plugin. It includes this plugin's ProductInfo.h, theme fragments and
# ui/PluginLookAndFeel.h by name, so source/ goes on the path of everything SharedCode
# compiles.
#
# The submodule is what CI and a release build against. To work on the kit, point
# CELINE_UI_DIR at a checkout beside the plugins instead: one working copy built by
# every plugin, so a change is made once and tried everywhere.
target_include_directories(SharedCode INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/source")

set(CELINE_UI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/modules/CelineUI" CACHE PATH "The CelineUI checkout to build against")

if (NOT EXISTS "${CELINE_UI_DIR}/CelineUI.cmake")
    message(FATAL_ERROR "CelineUI not found at ${CELINE_UI_DIR}. "
                        "Run: git submodule update --init --recursive")
endif ()

include("${CELINE_UI_DIR}/CelineUI.cmake")
# LEAN, the look this plugin shares with AURA, PHONICS and GALLERY: its typography, controls,
# windows and update prompts, from CelineUI/Lean.
target_link_libraries(SharedCode INTERFACE CelineUI CelineUILean)

# The circuit simulator lives in its own repository too,
# github.com/Celine-audio/CelineEngine, so it can be maintained on its own. The same rule
# as the kit: the submodule is what CI and a release build against, and
# CELINE_ENGINE_DIR points at a checkout beside the plugins to work on it.
set(CELINE_ENGINE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/modules/CelineEngine" CACHE PATH "The CelineEngine checkout to build against")

if (NOT EXISTS "${CELINE_ENGINE_DIR}/CelineEngine.cmake")
    message(FATAL_ERROR "CelineEngine not found at ${CELINE_ENGINE_DIR}. "
                        "Run: git submodule update --init --recursive")
endif ()

include("${CELINE_ENGINE_DIR}/CelineEngine.cmake")
target_link_libraries(SharedCode INTERFACE CelineEngine)

# Embeds everything in assets/ into the binary, but only if there is anything
# there: juce_add_binary_data refuses an empty source list, and nothing is
# embedded at the moment. Drop a file in assets/ and it comes back on its own.
file(GLOB_RECURSE AssetFiles CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/*")
list(FILTER AssetFiles EXCLUDE REGEX "/\\.DS_Store$")

if (AssetFiles)
    include(Assets)
endif ()

# MacOS only: Cleans up folder and target organization on Xcode.
include(XcodePrettify)

target_compile_definitions(SharedCode
        INTERFACE

        # Not used. Turning it on needs NEEDS_WEB_BROWSER in juce_add_plugin.
        JUCE_WEB_BROWSER=0

        # Curl only on Linux, where the update check's https needs it (NEEDS_CURL
        # above, and the link below so the Tests target gets it too).
        JUCE_USE_CURL=$<IF:$<PLATFORM_ID:Linux>,1,0>
        JUCE_VST3_CAN_REPLACE_VST2=0

        # Only the Standalone windows build is affected.
        JUCE_ASIO=1

        CMAKE_BUILD_TYPE="${CMAKE_BUILD_TYPE}"
        VERSION="${CURRENT_VERSION}"

        # JucePlugin_Name carries the version, which is no good for naming a
        # settings folder -- it would move on every patch bump. This is the name
        # to show people and to name folders after.
        # ASCII for the same reason PRODUCT_NAME is: this one becomes the
        # settings folder, so it is a path too.
        PRODUCT_NAME_WITHOUT_VERSION="Celine"
)

# Modules link to SharedCode with INTERFACE visibility so that both the plugin
# targets and the Tests target get them.
target_link_libraries(SharedCode
        INTERFACE
        juce_audio_utils
        juce_audio_processors
        juce_dsp
        juce_gui_basics
        juce_gui_extra
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_libraries(SharedCode INTERFACE juce::pkgconfig_JUCE_CURL_LINUX_DEPS)
endif ()

if (AssetFiles)
    target_link_libraries(SharedCode INTERFACE Assets)
endif ()

# Link the JUCE plugin targets our SharedCode target
target_link_libraries("${PROJECT_NAME}" PRIVATE SharedCode)

# IPP support, comment out to disable
include(PamplejuceIPP)

# Everything related to the tests target
include(Tests)

# The kit's own tests run in this suite, against this plugin's editor. They include
# helpers/test_helpers.h from here, so tests/ joins their path.
target_sources(Tests PRIVATE ${CELINE_UI_TESTS} ${CELINE_UI_LEAN_TESTS})
target_include_directories(Tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")

# A separate target for Benchmarks (keeps the Tests target fast)
include(Benchmarks)

# The Quick Look preview of a .celsch (Space on a sheet in the Finder): an app extension in
# the Standalone's PlugIns folder that draws the sheet with Céline's own canvas
# (source/ui/SheetPicture, source/quicklook). Céline's code is compiled into it the way the
# tests have it, and only what the drawing uses is kept (-dead_strip). Quick Look loads
# only signed, sandboxed extensions inside a signed app: the extension is signed with its
# sandbox, then the app around it (ad hoc, as the linker signs the rest of the build).
if (APPLE AND TARGET "${PROJECT_NAME}_Standalone")
    set(QuickLookTarget "${PROJECT_NAME}QuickLook")
    set(QuickLookDir "${CMAKE_CURRENT_SOURCE_DIR}/source/quicklook")

    add_executable(${QuickLookTarget} MACOSX_BUNDLE "${QuickLookDir}/PreviewProvider.mm")
    target_compile_definitions(${QuickLookTarget} PRIVATE $<TARGET_PROPERTY:${PROJECT_NAME},COMPILE_DEFINITIONS>)
    target_include_directories(${QuickLookTarget} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/source")
    target_link_libraries(${QuickLookTarget} PRIVATE SharedCode "-framework QuickLookUI" "-framework UniformTypeIdentifiers")
    target_link_options(${QuickLookTarget} PRIVATE -e _NSExtensionMain -fapplication-extension -Wl,-dead_strip)
    set_source_files_properties("${QuickLookDir}/PreviewProvider.mm" PROPERTIES COMPILE_OPTIONS -fobjc-arc)

    set_target_properties(${QuickLookTarget} PROPERTIES
            BUNDLE_EXTENSION appex
            MACOSX_BUNDLE_INFO_PLIST "${QuickLookDir}/Info.plist.in"
            MACOSX_BUNDLE_GUI_IDENTIFIER "${BUNDLE_ID}.QuickLook"
            MACOSX_BUNDLE_BUNDLE_NAME "${PROJECT_NAME}QuickLook"
            MACOSX_BUNDLE_SHORT_VERSION_STRING "${CURRENT_VERSION}"
            MACOSX_BUNDLE_BUNDLE_VERSION "${CURRENT_VERSION}")

    add_custom_command(TARGET ${QuickLookTarget} POST_BUILD
            COMMAND codesign --force --sign - --entitlements "${QuickLookDir}/QuickLook.entitlements"
                    "$<TARGET_BUNDLE_DIR:${QuickLookTarget}>"
            VERBATIM)

    # Into the app, which is then signed again around it. The app relinks whenever the
    # extension changes, so this runs again too.
    add_dependencies("${PROJECT_NAME}_Standalone" ${QuickLookTarget})
    set_property(TARGET "${PROJECT_NAME}_Standalone" APPEND PROPERTY LINK_DEPENDS "$<TARGET_FILE:${QuickLookTarget}>")

    add_custom_command(TARGET "${PROJECT_NAME}_Standalone" POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E rm -rf "$<TARGET_BUNDLE_CONTENT_DIR:${PROJECT_NAME}_Standalone>/PlugIns/$<TARGET_BUNDLE_DIR_NAME:${QuickLookTarget}>"
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:${PROJECT_NAME}_Standalone>/PlugIns"
            COMMAND ditto "$<TARGET_BUNDLE_DIR:${QuickLookTarget}>"
                    "$<TARGET_BUNDLE_CONTENT_DIR:${PROJECT_NAME}_Standalone>/PlugIns/$<TARGET_BUNDLE_DIR_NAME:${QuickLookTarget}>"
            COMMAND codesign --force --sign - "$<TARGET_BUNDLE_DIR:${PROJECT_NAME}_Standalone>"
            VERBATIM)
endif ()

# Output some config for CI (like our PRODUCT_NAME)
include(GitHubENV)
