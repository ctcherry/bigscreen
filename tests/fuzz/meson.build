# libFuzzer targets for the parsers of outside data (code-review ticket 63,
# finding BT-15). Built only with -Dfuzz=true on a clang build folder; run
# them with tools/fuzz.sh, which also says how to add one. Each is
# fuzz_<name>.c with its seeds in corpus/<name>/ and, where it helps, a
# dictionary in dict/<name>.dict.
fuzz_link = ['-fsanitize=fuzzer']
fuzz_targets = {
  'radarr_movies': {'deps': [core_dep]},
  'sonarr_series': {'deps': [core_dep]},
  'sonarr_episodes': {'deps': [core_dep]},
  'record_json': {'deps': [core_dep]},
  'config': {'deps': [core_dep]},
  'display_marker': {'deps': [display_shared_dep]},
  # The pure part of src/ui/hdmi_eld.c, without the rest of the UI library.
  'hdmi_eld': {'deps': [], 'sources': files('../../src/ui/hdmi_eld.c')},
  'art_pack': {'deps': [artwork_dep]},
  'image_header': {'deps': [artwork_dep]},
}
foreach name, t : fuzz_targets
  executable('fuzz_' + name, files('fuzz_' + name + '.c') + t.get('sources', []),
    include_directories: src_inc,
    dependencies: t['deps'],
    link_args: fuzz_link,
  )
endforeach
