# Copyright 2026 The Jidō Renga Authors
# SPDX-License-Identifier: MIT

libcrocushaiku = shared_library(
  'crocus_haiku',
  files(
    '../haiku-softpipe/SoftwareRenderer.cpp',
    '../haiku-softpipe/GalliumContext.cpp',
    'CrocusPresent.cpp',
  ),
  include_directories : [
    inc_include, inc_src, inc_mapi, inc_mesa, inc_gallium, inc_gallium_aux,
    inc_util, inc_haikugl, inc_gallium_drivers, inc_gallium_winsys,
    include_directories('../../frontends/hgl'),
  ],
  cpp_args : ['-DCROCUS_HAIKU'],
  gnu_symbol_visibility : 'hidden',
  link_args : [ld_args_bsymbolic, ld_args_gc_sections],
  link_with : [
    libglapi, libswhgl, libsthgl, libcompiler,
    libmesa, libglsl, libgallium, libgl,
  ],
  dependencies : [
    driver_crocus, driver_swrast, cpp.find_library('be'),
    cpp.find_library('translation'), cpp.find_library('network'), dep_unwind,
    idep_mesautil, idep_nir,
  ],
  install : true,
)
