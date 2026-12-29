# Unit tests -- plain executables, one per file, registered with ctest. Each
# returns non-zero on a failed CHECK (tests/ffb_test.h).

add_executable(test_version test_version.cpp)
target_include_directories(test_version PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(test_version PRIVATE /W3)
add_test(NAME test_version COMMAND test_version)

# The self-update's version compare and decision logic (#5), over a fake I/O --
# no network, no Windows calls, so only src/selfupdate.cpp is linked.
add_executable(test_selfupdate test_selfupdate.cpp ${CMAKE_SOURCE_DIR}/src/selfupdate.cpp)
target_include_directories(test_selfupdate PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(test_selfupdate PRIVATE /W3)
add_test(NAME test_selfupdate COMMAND test_selfupdate)

# The exe itself (Done bullet 1 of #2), as separate tests: with PASS_REGULAR_EXPRESSION
# set ctest ignores the exit code, so the output and the exit code cannot share one.
# Both run `FFB Co-op.exe --version`, which stops before any network or folder work
# (#6): the suite never depends on the network or on what the server serves. The
# flow's screens and exit codes are test_app's, over fakes.
# ffb_coop_exits_0: runs and exits 0 (no pass regex, so the exit code decides).
add_test(NAME ffb_coop_exits_0 COMMAND ffb_coop --version)
# ffb_coop_version_line: prints the version line first.
add_test(NAME ffb_coop_version_line COMMAND ffb_coop --version)
set_tests_properties(ffb_coop_version_line PROPERTIES
    PASS_REGULAR_EXPRESSION "^FFB Co-op [0-9]+\\.[0-9]+\\.[0-9]+")
# ffb_coop_offline_not_installed: the whole exe with no argument, in build\Release
# (no game, nothing installed). FFB_COOP_OFFLINE=1 makes every fetch fail
# (src/app_win.cpp), so this takes the offline path whatever the server serves.
# ctest pipes the output, so the key wait is skipped (WindowsAppIo::wait_key).
add_test(NAME ffb_coop_offline_not_installed COMMAND ffb_coop)
set_tests_properties(ffb_coop_offline_not_installed PROPERTIES
    PASS_REGULAR_EXPRESSION "Could not reach ffbcoop.com, and FFB Co-op is not installed in ")
# ffb_coop_offline_tries_mirror: the same run, and the exe's network is the
# ffbcoop.com-then-mirror one (#64): ffbcoop.com does not answer, so the mirror
# dl.ffbcoop.com is tried for games.json.
add_test(NAME ffb_coop_offline_tries_mirror COMMAND ffb_coop)
set_tests_properties(ffb_coop_offline_tries_mirror PROPERTIES
    PASS_REGULAR_EXPRESSION "\\[!\\] ffbcoop\\.com stalled on games\\.json -- fetching it from dl\\.ffbcoop\\.com")
# ffb_coop_report_not_set_up: `FFB Co-op.exe --report` in build\Release, where no
# start has kept a games.json (#51): the screen says so and exits 1, with no
# network asked (FFB_COOP_OFFLINE=1 besides) and no key wait under ctest's pipes.
add_test(NAME ffb_coop_report_not_set_up COMMAND ffb_coop --report)
set_tests_properties(ffb_coop_report_not_set_up PROPERTIES
    PASS_REGULAR_EXPRESSION "Report a bug needs FFB Co-op set up in .* first\\.")
# Every test that runs the exe: never the live server, and never a hang.
set_tests_properties(ffb_coop_exits_0 ffb_coop_version_line ffb_coop_offline_not_installed
    ffb_coop_offline_tries_mirror ffb_coop_report_not_set_up PROPERTIES ENVIRONMENT "FFB_COOP_OFFLINE=1" TIMEOUT 30)

# #74: the server's old name is not in the built exe. test_exe_text reads the exe
# file and fails when it holds the text "coopmods.com" in any letter case, as
# 8-bit text or UTF-16; it also fails when it cannot find "ffbcoop.com" there,
# so an unreadable or empty file is never a pass. The exe is not run.
add_executable(test_exe_text test_exe_text.cpp)
target_compile_options(test_exe_text PRIVATE /W3)
add_test(NAME ffb_coop_no_old_name COMMAND test_exe_text $<TARGET_FILE:ffb_coop>)

# #76: the built exe carries no build time. test_exe_stamp reads the exe file and
# fails unless the linker marked it as reproducible (/Brepro in CMakeLists.txt).
add_executable(test_exe_stamp test_exe_stamp.cpp)
target_compile_definitions(test_exe_stamp PRIVATE NOMINMAX)
target_compile_options(test_exe_stamp PRIVATE /W3)
add_test(NAME ffb_coop_no_build_time COMMAND test_exe_stamp $<TARGET_FILE:ffb_coop>)

# games.json parser and the network file-name rule (#3). third_party/json.hpp is
# nlohmann/json 3.12.0, the copy mewgenics-coop's loader uses.
add_executable(test_games test_games.cpp ${CMAKE_SOURCE_DIR}/src/games.cpp ${CMAKE_SOURCE_DIR}/src/plain_name.cpp)
target_include_directories(test_games PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/third_party)
# The checked-in site/games.json.in and site/dev-games.json.in are read too (#49's logs blocks).
target_compile_definitions(test_games PRIVATE FFB_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_options(test_games PRIVATE /W3)
add_test(NAME test_games COMMAND test_games)

# #49: which logs a bug report offers and ticks, in real temporary folders.
add_executable(test_log_finder test_log_finder.cpp ${CMAKE_SOURCE_DIR}/src/log_finder.cpp ${CMAKE_SOURCE_DIR}/src/channel.cpp)
target_include_directories(test_log_finder PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(test_log_finder PRIVATE NOMINMAX)
target_compile_options(test_log_finder PRIVATE /W3)
add_test(NAME test_log_finder COMMAND test_log_finder)

# #50: the gzip writer a report packs its files with (src/gzip.h, ported from
# mewgenics-coop), read back by the tests' own decoder (tests/ffb_inflate.h).
add_executable(test_gzip test_gzip.cpp)
target_include_directories(test_gzip PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(test_gzip PRIVATE /W3)
add_test(NAME test_gzip COMMAND test_gzip)

# #50: a report scrubbed, packed and sent to the shared launcher upload route,
# over a fake network that records the POST, with real files in a temporary folder.
add_executable(test_report test_report.cpp ${CMAKE_SOURCE_DIR}/src/report.cpp ${CMAKE_SOURCE_DIR}/src/net.cpp
    ${CMAKE_SOURCE_DIR}/src/channel.cpp)
target_include_directories(test_report PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/third_party)
target_compile_definitions(test_report PRIVATE NOMINMAX)
target_compile_options(test_report PRIVATE /W3)
add_test(NAME test_report COMMAND test_report)

# Game-folder finder (#3).
add_executable(test_finder test_finder.cpp ${CMAKE_SOURCE_DIR}/src/finder.cpp ${CMAKE_SOURCE_DIR}/src/games.cpp ${CMAKE_SOURCE_DIR}/src/plain_name.cpp)
target_include_directories(test_finder PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/third_party)
target_compile_options(test_finder PRIVATE /W3)
add_test(NAME test_finder COMMAND test_finder)

# #4: sha256 (src/net.cpp) and the package update (src/package.cpp), with a fake network.
# net.cpp sends the dev credential (#26), so everything that links it links src/channel.cpp too.
add_executable(test_sha256 test_sha256.cpp ${CMAKE_SOURCE_DIR}/src/net.cpp ${CMAKE_SOURCE_DIR}/src/channel.cpp)
target_include_directories(test_sha256 PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME test_sha256 COMMAND test_sha256)
add_executable(test_package test_package.cpp ${CMAKE_SOURCE_DIR}/src/package.cpp ${CMAKE_SOURCE_DIR}/src/net.cpp ${CMAKE_SOURCE_DIR}/src/channel.cpp ${CMAKE_SOURCE_DIR}/src/plain_name.cpp
    ${CMAKE_SOURCE_DIR}/src/signature.cpp ${CMAKE_SOURCE_DIR}/third_party/tweetnacl.c)
target_include_directories(test_package PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/third_party)
add_test(NAME test_package COMMAND test_package)

# #21: the ed25519 signature check -- RFC 8032 vectors, the .sig format, and the
# valid / missing / wrong-key / tampered-byte cases on a games.json and a manifest.
# tests/ffb_sign_test.h signs fixtures with the RFC 8032 test key, never the real one.
add_executable(test_signature test_signature.cpp ${CMAKE_SOURCE_DIR}/src/signature.cpp ${CMAKE_SOURCE_DIR}/third_party/tweetnacl.c)
target_include_directories(test_signature PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/third_party)
target_compile_options(test_signature PRIVATE /W3)
add_test(NAME test_signature COMMAND test_signature)

# #6: the start flow over a fake network, self-update, process start and key press,
# against a real temporary game folder; #51: the Report a bug screen over fake typed
# lines, a fake clipboard and real log files in that folder.
add_executable(test_app test_app.cpp ${CMAKE_SOURCE_DIR}/src/app.cpp ${CMAKE_SOURCE_DIR}/src/selfupdate.cpp
    ${CMAKE_SOURCE_DIR}/src/report_screen.cpp ${CMAKE_SOURCE_DIR}/src/report.cpp ${CMAKE_SOURCE_DIR}/src/log_finder.cpp
    ${CMAKE_SOURCE_DIR}/src/games.cpp ${CMAKE_SOURCE_DIR}/src/finder.cpp ${CMAKE_SOURCE_DIR}/src/plain_name.cpp
    ${CMAKE_SOURCE_DIR}/src/package.cpp ${CMAKE_SOURCE_DIR}/src/net.cpp ${CMAKE_SOURCE_DIR}/src/channel.cpp
    ${CMAKE_SOURCE_DIR}/src/signature.cpp ${CMAKE_SOURCE_DIR}/third_party/tweetnacl.c)
target_include_directories(test_app PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/third_party)
target_compile_definitions(test_app PRIVATE NOMINMAX)
add_test(NAME test_app COMMAND test_app)

# #6: the command line handed to the package launcher -- quoting and passthrough.
add_executable(test_cmdline test_cmdline.cpp ${CMAKE_SOURCE_DIR}/src/app.cpp ${CMAKE_SOURCE_DIR}/src/selfupdate.cpp
    ${CMAKE_SOURCE_DIR}/src/report_screen.cpp ${CMAKE_SOURCE_DIR}/src/report.cpp ${CMAKE_SOURCE_DIR}/src/log_finder.cpp
    ${CMAKE_SOURCE_DIR}/src/games.cpp ${CMAKE_SOURCE_DIR}/src/finder.cpp ${CMAKE_SOURCE_DIR}/src/plain_name.cpp
    ${CMAKE_SOURCE_DIR}/src/package.cpp ${CMAKE_SOURCE_DIR}/src/net.cpp ${CMAKE_SOURCE_DIR}/src/channel.cpp
    ${CMAKE_SOURCE_DIR}/src/signature.cpp ${CMAKE_SOURCE_DIR}/third_party/tweetnacl.c)
target_include_directories(test_cmdline PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/third_party)
target_compile_definitions(test_cmdline PRIVATE NOMINMAX)
add_test(NAME test_cmdline COMMAND test_cmdline)

# #28: the package launcher's environment -- SteamAppId and SteamGameId when
# games.json knows the Steam app id, the parent's environment otherwise.
add_executable(test_child_env test_child_env.cpp ${CMAKE_SOURCE_DIR}/src/child_env.cpp)
target_include_directories(test_child_env PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(test_child_env PRIVATE /W3)
add_test(NAME test_child_env COMMAND test_child_env)

# #26: the dev channel -- the channel table, the base64 and the rule that sends the
# dev credential to ffbcoop.com/dev/ and nowhere else (#74: not to the server's old name).
add_executable(test_channel test_channel.cpp ${CMAKE_SOURCE_DIR}/src/channel.cpp)
target_include_directories(test_channel PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(test_channel PRIVATE /W3)
add_test(NAME test_channel COMMAND test_channel)

# #64: ffbcoop.com first, the mirror dl.ffbcoop.com when it stalls -- which URLs
# have a mirror form, the fallback before the first byte and halfway, the dev
# channel kept off the mirror, every URL asked as written, over a fake inner network.
add_executable(test_mirror test_mirror.cpp ${CMAKE_SOURCE_DIR}/src/net.cpp ${CMAKE_SOURCE_DIR}/src/channel.cpp)
target_include_directories(test_mirror PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(test_mirror PRIVATE /W3)
add_test(NAME test_mirror COMMAND test_mirror)

# #64: the real WinHttpNet against a server on 127.0.0.1 that stops sending: no
# data for 15 s, before the first byte or mid-transfer, is status 0; a transfer
# that keeps moving is not cut. About a minute.
add_executable(test_winhttp_stall test_winhttp_stall.cpp ${CMAKE_SOURCE_DIR}/src/net.cpp ${CMAKE_SOURCE_DIR}/src/channel.cpp)
target_include_directories(test_winhttp_stall PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(test_winhttp_stall PRIVATE /W3)
target_link_libraries(test_winhttp_stall PRIVATE winhttp ws2_32)
add_test(NAME test_winhttp_stall COMMAND test_winhttp_stall)
set_tests_properties(test_winhttp_stall PROPERTIES TIMEOUT 120)

# #26: ffb_version.h built with the dev switch, as the ffb_coop_dev target builds it.
add_executable(test_version_dev test_version_dev.cpp ${CMAKE_SOURCE_DIR}/src/channel.cpp)
target_include_directories(test_version_dev PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(test_version_dev PRIVATE FFB_DEV_CHANNEL)
target_compile_options(test_version_dev PRIVATE /W3)
add_test(NAME test_version_dev COMMAND test_version_dev)

# #26: the dev exe itself, the same three checks as FFB Co-op.exe's above. It
# prints its own name and dev version, and offline it says the dev package is
# not installed (FFB_COOP_OFFLINE=1). Only when it is built (-DFFB_BUILD_DEV=ON).
if(TARGET ffb_coop_dev)
    add_test(NAME ffb_coop_dev_exits_0 COMMAND ffb_coop_dev --version)
    add_test(NAME ffb_coop_dev_version_line COMMAND ffb_coop_dev --version)
    set_tests_properties(ffb_coop_dev_version_line PROPERTIES
        PASS_REGULAR_EXPRESSION "^FFB Co-op - dev [0-9]+\\.0\\.[1-9][0-9]*")
    add_test(NAME ffb_coop_dev_offline_not_installed COMMAND ffb_coop_dev)
    set_tests_properties(ffb_coop_dev_offline_not_installed PROPERTIES
        PASS_REGULAR_EXPRESSION "Could not reach ffbcoop.com, and FFB Co-op is not installed in ")
    set_tests_properties(ffb_coop_dev_exits_0 ffb_coop_dev_version_line ffb_coop_dev_offline_not_installed
        PROPERTIES ENVIRONMENT "FFB_COOP_OFFLINE=1" TIMEOUT 30)
    # #74: the dev exe holds no "coopmods.com" either (test_exe_text, above).
    add_test(NAME ffb_coop_dev_no_old_name COMMAND test_exe_text $<TARGET_FILE:ffb_coop_dev>)
    # #76: nor a build time (test_exe_stamp, above).
    add_test(NAME ffb_coop_dev_no_build_time COMMAND test_exe_stamp $<TARGET_FILE:ffb_coop_dev>)
endif()

# #26: cmake/dev_password.cmake -- where the dev exe's shared password is read
# from at build time, and that a build with none stops. It never reads the real one.
add_test(NAME test_dev_password
         COMMAND ${CMAKE_COMMAND} -DSCRIPT=${CMAKE_SOURCE_DIR}/cmake/dev_password.cmake
                 -DWORK=${CMAKE_CURRENT_BINARY_DIR}/dev_password_work -P ${CMAKE_CURRENT_SOURCE_DIR}/test_dev_password.cmake)

# tools/publish.py, the SHIP_CMD (#7): its Python unit tests, so TEST_CMD runs them beside the C++
# ones. CI runs the same suite in .github/workflows/doc-rules.yml.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME test_publish
             COMMAND ${Python3_EXECUTABLE} -m unittest discover -s tests -p test_publish.py
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    add_test(NAME test_defender_scan   # #73: tools/defender_scan.py, which publish.py calls
             COMMAND ${Python3_EXECUTABLE} -m unittest discover -s tests -p test_defender_scan.py
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    add_test(NAME test_authenticode   # #71: tools/authenticode.py, which signs the exe and checks it for publish.py
             COMMAND ${Python3_EXECUTABLE} -m unittest discover -s tests -p test_authenticode.py
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    add_test(NAME test_dev_sweep       # #88: tools/vm_dev_sweep.ps1, on a sandbox with a made-up password
             COMMAND ${Python3_EXECUTABLE} -m unittest discover -s tests -p test_dev_sweep.py
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
else()
    message(WARNING "no Python 3 found: test_publish, test_defender_scan, test_authenticode and test_dev_sweep are not registered")
endif()
