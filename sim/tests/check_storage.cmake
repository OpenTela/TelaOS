cmake_minimum_required(VERSION 3.16)

string(RANDOM LENGTH 12 ALPHABET "0123456789abcdef" run_id)
set(root "${TEST_ROOT}/${run_id}")
set(fixture "${root}/fixtures")
set(profile "${root}/профиль с пробелами")
set(snapshot "${profile}/littlefs.bin")
file(MAKE_DIRECTORY "${fixture}/apps/profile_probe" "${fixture}/apps/profile_erase")
file(WRITE "${fixture}/apps/profile_probe/profile_probe.bax" [=[
<app os="1.0" title="Profile probe" version="0.1" category="test">
  <ui default="/main">
    <page id="main">
      <label id="result" x="10%" y="10%">{result}</label>
      <button x="10%" y="30%" w="40%" h="50" onclick="saveProbe">Save</button>
      <button x="10%" y="55%" w="40%" h="50" onclick="readProbe">Read</button>
      <button x="10%" y="80%" w="40%" h="50" onclick="tryChild">Create child</button>
      <button x="60%" y="80%" w="35%" h="50" onclick="recreateDir">Reuse</button>
    </page>
  </ui>
  <state>
    <string name="result" default="Ready"/>
  </state>
  <script language="lua">
    function saveProbe()
      local doc = YAML.loadText("token: user\n")
      state.result = doc:save("/probe.yml") and "Saved" or "Error"
    end

    function tryChild()
      local doc = YAML.loadText("token: bad\n")
      state.result = doc:save("/probe.yml/child.yml") and "Unexpected" or "Rejected"
    end

    function recreateDir()
      local doc = YAML.loadText("token: own\n")
      state.result = doc:save("/apps/profile_erase/own.yml") and "Reused" or "Error"
    end

    local function token(path)
      local doc = YAML.load(path)
      return doc and doc:get("token") or "missing"
    end

    function readProbe()
      state.result = token("/probe.yml") .. " / " .. token("/stock.yml") .. " / "
                     .. token("/apps/profile_erase/settings.yml") .. " / "
                     .. token("/apps/profile_erase/new.yml") .. " / "
                     .. token("/apps/profile_erase/own.yml")
    end
  </script>
</app>
]=])
file(WRITE "${fixture}/apps/profile_erase/profile_erase.bax" [=[
<app os="1.0" title="Profile erase" version="0.1">
  <ui default="/main"><page id="main"><label>Erase this app</label></page></ui>
</app>
]=])
file(WRITE "${fixture}/apps/profile_erase/settings.yml" "token: present\n")
file(WRITE "${fixture}/probe.yml" "token: default\n")
file(WRITE "${fixture}/stock.yml" "token: original\n")

set(launch "wait 300\n> app launch profile_probe\nwait 800\n")
set(save "${launch}tap \"Save\"\nwait 200\nexpect @result \"Saved\"\n")
set(read "${launch}tap \"Read\"\nwait 200\n")

function(run_scenario name script expected_failure)
  file(WRITE "${root}/${name}.sim" "${script}")
  execute_process(
    COMMAND "${SIMULATOR}" --headless --extra-data "${fixture}"
      --script "${root}/${name}.sim" ${ARGN}
    WORKING_DIRECTORY "${root}"
    RESULT_VARIABLE result OUTPUT_VARIABLE log ERROR_VARIABLE err TIMEOUT 20
  )
  if(expected_failure)
    if(result STREQUAL "0" OR NOT err MATCHES "Storage: ${expected_failure}")
      message(FATAL_ERROR "${name} expected storage error '${expected_failure}', got ${result}\n${log}\n${err}")
    endif()
  elseif(NOT result STREQUAL "0")
    message(FATAL_ERROR "${name} failed (${result})\n${log}\n${err}")
  endif()
endfunction()

run_scenario(write "${save}> app delete profile_erase\nwait 200\ntap \"Reuse\"\nwait 200\nexpect @result \"Reused\"\n"
  "" --profile "${profile}")
if(NOT EXISTS "${snapshot}")
  message(FATAL_ERROR "The simulator did not write the profile snapshot")
endif()

# Model a new package containing updated defaults and an additional file in the deleted app.
file(WRITE "${fixture}/probe.yml" "token: packaged\n")
file(WRITE "${fixture}/stock.yml" "token: updated\n")
file(WRITE "${fixture}/apps/profile_erase/new.yml" "token: added\n")
set(reopen "${read}expect @result \"user / updated / missing / missing / own\"\n")
file(WRITE "${profile}/littlefs.tmp" "interrupted write")
run_scenario(reopen "${reopen}" "" --profile "${profile}")
run_scenario(reject_child "${launch}tap \"Create child\"\nwait 200\nexpect @result \"Rejected\"\n" "" --profile "${profile}")
run_scenario(ephemeral_write "${save}" "")
run_scenario(isolated "${read}expect @result \"packaged / updated / present / added / missing\"\n" "")
run_scenario(recover_temp "${save}" "" --profile "${profile}")
if(EXISTS "${profile}/littlefs.tmp")
  message(FATAL_ERROR "The simulator did not replace the interrupted write")
endif()

# An unusable temp path must report the write error and preserve the last committed snapshot.
file(SHA256 "${snapshot}" before)
file(MAKE_DIRECTORY "${profile}/littlefs.tmp")
run_scenario(write_error "${save}" "cannot clear temporary snapshot" --profile "${profile}")
file(SHA256 "${snapshot}" after)
if(NOT before STREQUAL after OR NOT IS_DIRECTORY "${profile}/littlefs.tmp")
  message(FATAL_ERROR "A failed write changed the previous snapshot or removed the blocked path")
endif()
run_scenario(recover "${reopen}" "" --profile "${profile}")

set(corrupt "${root}/corrupt")
file(MAKE_DIRECTORY "${corrupt}")
file(WRITE "${corrupt}/littlefs.bin" "incomplete profile")
run_scenario(corrupt "${read}" "cannot read profile snapshot" --profile "${corrupt}")
file(READ "${corrupt}/littlefs.bin" contents)
if(NOT contents STREQUAL "incomplete profile")
  message(FATAL_ERROR "The simulator changed a corrupt snapshot")
endif()
