# Copyright (C) 2006 Reuben Thomas <rrt@sc3d.org>
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the
# Free Software Foundation; either version 2 of the License, or (at your
# option) any later version.
#
# This program is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General
# Public License for more details.
#
# You should have received a copy of the GNU General Public License along
# with this program; if not, write to the Free Software Foundation, Inc.,
# 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.

## Process this file with automake to produce Makefile.in

ACLOCAL_AMFLAGS = -I m4

SUBDIRS = libdolbyb libebur128 lpc10 libgsm src test
DIST_SUBDIRS = libdolbyb libebur128 lpc10 libgsm src test

RM = rm -f

# man pages are not considered to be sources, so need to add "dist_"
# prefix to ensure they are added to the distribution.
dist_man_MANS = sox.1 soxi.1 soxeffect_ng.7 soxformat_ng.7 \
                libsox_ng.3 libsoxeffect_ng.3 libsoxformat_ng.3
EXTRA_DIST = sox.txt soxi.txt soxeffect_ng.txt soxformat_ng.txt \
             libsox_ng.txt libsoxeffect_ng.txt libsoxformat_ng.txt \
             sox.pdf soxi.pdf soxeffect_ng.pdf soxformat_ng.pdf \
             libsox_ng.pdf libsoxeffect_ng.pdf libsoxformat_ng.pdf \
             ltmain.sh compile missing install-sh config.guess config.sub \
	     sox_ng.pc.in sox_dsd.mk COPYING AUTHORS INSTALL \
	     README.win32 scripts/batch-example.bat \
	     README.md RULES.md RULES-issues.md RULES-wiki.md \
	     docs/UPSTREAM.md \
	     tests/sync/test_url_process.py tests/sync/test_p10_path.py \
             tests/sync/test_p16_p18_path.py tests/sync/test_waveaudio_teardown.py \
	     README.sh FEATURES.in test/* issues wiki/* \
             tests/rename_smoke.sh \
             tests/dsd/test_cli_usability.py tests/dsd/test_loud_encode.py \
             docs/dsd/USING_SOX_DSD.md docs/dsd/CLI_USABILITY_DESIGN.md \
             docs/dsd/LOUD_PCM_ENCODE_2026-11-04.md \
             tests/pcm64/run.py tests/pcm64/pcm_identity.py tests/pcm64/coordinator_probe.c tests/pcm64/pcm64_probe.c tests/pcm64/wav_io_probe.c tests/pcm64/wav_fault_shim.c tests/pcm64/wav_fenv_preload.c tests/pcm64/io_wav.py tests/pcm64/test_io_wav_harness.py tests/pcm64/binary_receipts.py tests/pcm64/io_flac.py tests/pcm64/flac_io_probe.c tests/pcm64/flac_fixtures.py tests/pcm64/test_binary_receipts.py tests/pcm64/large_wav.py \
             tests/pcm64/fixtures/signed-8bit-1ch-127frames.flac \
             tests/pcm64/fixtures/signed-8bit-2ch-5073frames.flac \
             tests/pcm64/fixtures/signed-16bit-1ch-191frames.flac \
             tests/pcm64/fixtures/signed-16bit-6ch-4497frames.flac \
             tests/pcm64/fixtures/signed-24bit-2ch-4973frames.flac \
             tests/pcm64/fixtures/signed-24bit-6ch-5123frames.flac \
             tests/pcm64/fixtures/signed-32bit-1ch-8193frames.flac \
             tests/pcm64/fixtures/signed-32bit-2ch-5193frames.flac \
             tests/pcm64/fixtures/signed-32bit-6ch-4113frames.flac

if HAVE_PKGCONFIG
pkgconfig_DATA = sox_ng.pc
endif

play.1 rec.1: sox.1
	@$(RM) $@ && $(LN_S) $< $@

README: README.sh FEATURES.in
	./README.sh

# Rule for making text man pages.  Uses GNU nroff's -c so not portable.
.1.txt:
	tbl $(srcdir)/$< | LANG=C LC_ALL=C nroff -man -c | sed 's/.\x08//g' > $@
.3.txt:
	tbl $(srcdir)/$< | LANG=C LC_ALL=C nroff -man -c | sed 's/.\x08//g' > $@
.7.txt:
	tbl $(srcdir)/$< | LANG=C LC_ALL=C nroff -man -c | sed 's/.\x08//g' > $@

DOCTXT = sox.txt soxi.txt soxeffect_ng.txt soxformat_ng.txt \
         libsox_ng.txt libsoxeffect_ng.txt libsoxformat_ng.txt README
txt: $(DOCTXT)

# Rule for making PDF man pages
.1.pdf:
	pdfroff -t -man --no-toc-relocation -Tps $(srcdir)/$< > $@
.3.pdf:
	pdfroff -t -man --no-toc-relocation -Tps $(srcdir)/$< > $@
.7.pdf:
	pdfroff -t -man --no-toc-relocation -Tps $(srcdir)/$< > $@

DOCPDF = sox.pdf soxi.pdf soxeffect_ng.pdf soxformat_ng.pdf \
         libsox_ng.pdf libsoxeffect_ng.pdf libsoxformat_ng.pdf
pdf: $(DOCPDF)

install-pdf: pdf
	@$(NORMAL_INSTALL)
	test -z "$(pdfdir)" || $(MKDIR_P) "$(DESTDIR)$(pdfdir)"
	@list='$(DOCPDF)'; for p in $$list; do \
	  if test -f "$$p"; then d=; else d="$(srcdir)/"; fi; \
	  f=$(am__strip_dir) \
	  echo " $(INSTALL_DATA) '$$d$$p' '$(DESTDIR)$(pdfdir)/$$f'"; \
	  $(INSTALL_DATA) "$$d$$p" "$(DESTDIR)$(pdfdir)/$$f"; \
	  done

uninstall-pdf:
	@$(NORMAL_UNINSTALL)
	@list='$(DOCPDF)'; for p in $$list; do \
	  f=$(am__strip_dir) \
	  echo " $(RM) '$(DESTDIR)$(pdfdir)/$$f'"; \
	  $(RM) "$(DESTDIR)$(pdfdir)/$$f"; \
	  done

clean-local:
	$(RM) -r -f cmake_install.cmake CMakeFiles */CMakeFiles CMakeCache.txt

distclean-local:
	$(RM) mingw32-config.cache
	$(RM) -r -f soxpng

CLEANFILES = $(DOCTXT) $(DOCPDF) README

# Rule for making HTML man pages
#
# Get rid on unneeded Content-Type, man directory and manpage index in extension.
# e.g. ../man1/soxi.1.html becomes ../soxi.html
# Return to Main Contents and link to man2html are also modified.
FIXHTML = sed 's,<head>,&<link rel="stylesheet" href="http://sox.sourceforge.net/pub/skins/sox/sox.css" type="text/css"></link>,' 

.1.html:
	groff -t -man -Thtml -P -Dsoxpng $(srcdir)/$< | $(FIXHTML) > $@
.3.html:
	groff -t -man -Thtml -P -Dsoxpng $(srcdir)/$< | $(FIXHTML) > $@
.7.html:
	groff -t -man -Thtml -P -Dsoxpng $(srcdir)/$< | $(FIXHTML) > $@

DOCHTML = sox.html soxi.html soxeffect_ng.html soxformat_ng.html \
          libsox_ng.html libsoxeffect_ng.html libsoxformat_ng.html
html: $(DOCHTML)

install-html: html 	 
	@$(NORMAL_INSTALL) 	 
	test -z "$(htmldir)/soxpng" || $(MKDIR_P) "$(DESTDIR)$(htmldir)/soxpng"
	@list='$(DOCHTML)'; for p in $$list; do \
	if test -f "$$p"; then d=; else d="$(srcdir)/"; fi; \
	f=$(am__strip_dir) \
	echo " $(INSTALL_DATA) '$$d$$p' '$(DESTDIR)$(htmldir)//$$f'"; \
	$(INSTALL_DATA) "$$d$$p" "$(DESTDIR)$(htmldir)/$$f"; \
	done; \
	@for p in soxpng/*; do \
	if test -f "$$p"; then d=; else d="$(srcdir)"; fi; \
	f=$(am__strip_dir) \
	echo " $(INSTALL_DATA) '$$d$$p' '$(DESTDIR)$(htmldir)/soxpng/$$f'"; \
	$(INSTALL_DATA) "$$d$$p" "$(DESTDIR)$(htmldir)/soxpng/$$f"; \
	done

uninstall-html: 	 
	@$(NORMAL_UNINSTALL)
	@list='$(DOCHTML)'; for p in $$list; do \
	f=$(am__strip_dir) \
	echo " $(RM) '$(DESTDIR)$(htmldir)/$$f'"; \
	$(RM) "$(DESTDIR)$(htmldir)/$$f"; \
	done; \
	$(RM) -fr "$(DESTDIR)$(htmldir)/soxpng";

DISTCLEANFILES = $(DOCHTML) $(DOCPDF)
MAINTAINERCLEANFILES = $(DOCTXT)

# These commands use the same implementation, dispatched by argv[0].
# Keep the old _ng entry points for existing users; plain names are canonical.
install-data-hook:
	@if test "$(PLAYRECLINKS)" = "yes"; then \
		cd $(DESTDIR)$(mandir)/man1 && \
		$(RM) play.1 rec.1 play_ng.1 rec_ng.1 && \
		$(LN_S) sox.1 play.1 && $(LN_S) sox.1 rec.1 && \
		$(LN_S) sox.1 play_ng.1 && $(LN_S) sox.1 rec_ng.1; \
	fi
	@if test "$(SYMLINKS)" = "yes"; then \
		cd $(DESTDIR)$(mandir)/man1 && \
		$(RM) sox_ng.1 soxi_ng.1 && \
		$(LN_S) sox.1 sox_ng.1 && $(LN_S) soxi.1 soxi_ng.1; \
	fi
	@if test "$(REPLACE)" = "yes"; then \
		cd $(DESTDIR)$(mandir)/man3 && $(RM) libsox.3 && $(LN_S) libsox_ng.3 libsox.3; \
		cd $(DESTDIR)$(mandir)/man3 && $(RM) libsoxeffect.3 && $(LN_S) libsoxeffect_ng.3 libsoxeffect.3; \
		cd $(DESTDIR)$(mandir)/man3 && $(RM) libsoxformat.3 && $(LN_S) libsoxformat_ng.3 libsoxformat.3; \
		cd $(DESTDIR)$(mandir)/man7 && $(RM) soxeffect.7 && $(LN_S) soxeffect_ng.7 soxeffect.7; \
		cd $(DESTDIR)$(mandir)/man7 && $(RM) soxformat.7 && $(LN_S) soxformat_ng.7 soxformat.7; \
		if test "$(pkgconfigdir)"; then \
			cd $(DESTDIR)$(pkgconfigdir); \
			$(RM) "sox.pc"; $(LN_S) sox_ng.pc sox.pc; \
		fi; \
	fi

uninstall-hook:
	@if test "$(PLAYRECLINKS)" = "yes"; then \
		$(RM) $(DESTDIR)$(mandir)/man1/play.1 $(DESTDIR)$(mandir)/man1/rec.1 \
			$(DESTDIR)$(mandir)/man1/play_ng.1 $(DESTDIR)$(mandir)/man1/rec_ng.1; \
	fi
	@if test "$(SYMLINKS)" = "yes"; then \
		$(RM) $(DESTDIR)$(mandir)/man1/sox_ng.1 $(DESTDIR)$(mandir)/man1/soxi_ng.1; \
	fi
	@if test "$(REPLACE)" = "yes"; then \
		$(RM) $(DESTDIR)$(mandir)/man3/libsox.3; \
		$(RM) $(DESTDIR)$(mandir)/man3/libsoxeffect.3; \
		$(RM) $(DESTDIR)$(mandir)/man3/libsoxformat.3; \
		$(RM) $(DESTDIR)$(mandir)/man7/soxformat.7; \
		$(RM) $(DESTDIR)$(mandir)/man7/soxeffect.7; \
		if test "$(pkgconfigdir)"; then \
			cd $(DESTDIR)$(pkgconfigdir); \
			$(RM) "sox.pc"; \
		fi; \
	fi

# Automatically update libtool script if it gets out-of-date
libtool: $(LIBTOOL_DEPS)
	$(SHELL) ./config.status --recheck

# MXE consumes a *local SoX DSD* dist tarball. Never substitute upstream
# SoX-NG: that would silently ship a different program without our DSD work.
winexe-prepare:
	test -d mxe || git clone https://github.com/mxe/mxe
	$(MAKE) -s dist
	cp "$(PACKAGE)-$(VERSION).tar.gz" mxe/pkg/
	sed '/_VERSION *:= /s/:=.*/:= $(PACKAGE_VERSION)/' sox_dsd.mk | \
	sed '/_CHECKSUM *:= /s/:=.*/:= '\
"`sha256sum "$(PACKAGE)-$(VERSION).tar.gz" | sed 's/[ \t].*//'`"/ > mxe/src/sox_dsd.mk

win32.exe: winexe-prepare
	cd mxe && make MXE_TARGETS=i686-w64-mingw32.static sox_dsd
	cp mxe/usr/i686-w64-mingw32.static/bin/sox.exe win32.exe

win64.exe: winexe-prepare
	cd mxe && make MXE_TARGETS=x86_64-w64-mingw32.static sox_dsd
	cp mxe/usr/x86_64-w64-mingw32.static/bin/sox.exe win64.exe

# A small rename-only smoke test independent of the historical DSD gate.
.PHONY: check-rename
check-rename: all
	$(LIBTOOL) --mode=execute -dlopen $(abs_builddir)/src/libsox_ng.la \
	  $(SHELL) $(srcdir)/tests/rename_smoke.sh $(abs_builddir)/src "$(SYMLINKS)" "$(PLAYRECLINKS)"

# Release-facing command/format acceptance independent of historic phase gates.
# Uses independently generated PCM and DSD test material; no music files needed.
.PHONY: check-dsd-cli
check-dsd-cli: all
	PYTHONDONTWRITEBYTECODE=1 PYTHONPATH="$(abs_srcdir)/tests/dsd" \
	  python3 "$(abs_srcdir)/tests/dsd/test_cli_usability.py" \
	  --sox "$(abs_builddir)/src/sox"
	$(MAKE) check-dsd-loud-encode
	$(MAKE) check-dsd-resonator
	$(MAKE) check-dsd-sdm12
	$(MAKE) check-dsd-sdm10

# Exact owner synthetic silence fixtures, supplied by the verified owner return.
.PHONY: check-dsd-owner-edge
check-dsd-owner-edge: all
	@test -n "$(DSD_OWNER_EDGE_INPUTS)" || { echo "Set DSD_OWNER_EDGE_INPUTS to the verified owner-return inputs directory"; exit 2; }
	python3 "$(abs_srcdir)/tests/dsd/test_owner_edge.py" --sox "$(abs_builddir)/src/sox" --inputs "$(DSD_OWNER_EDGE_INPUTS)"

# Synthetic stereo independence, edge counts and high-rate routes.
.PHONY: check-dsd-edge-extended
check-dsd-edge-extended: all
	@test -n "$(DSD_OWNER_EDGE_INPUTS)" || { echo "Set DSD_OWNER_EDGE_INPUTS to the verified owner-return inputs directory"; exit 2; }
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_edge_extended.py" --sox "$(abs_builddir)/src/sox" --inputs "$(DSD_OWNER_EDGE_INPUTS)"

# Exact separately built comparator supplied by the qualification operator.
.PHONY: check-dsd-edge-comparator
check-dsd-edge-comparator: all
	@test -n "$(DSD_OWNER_EDGE_INPUTS)" && test -n "$(DSD_EDGE_COMPARATOR)" && test -n "$(DSD_EDGE_ENCODER)" || { echo "Set DSD_OWNER_EDGE_INPUTS, DSD_EDGE_COMPARATOR and DSD_EDGE_ENCODER to verified inputs/binaries"; exit 2; }
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_edge_comparator.py" --sox "$(abs_builddir)/src/sox" --inputs "$(DSD_OWNER_EDGE_INPUTS)" --comparator "$(DSD_EDGE_COMPARATOR)" --encoder "$(DSD_EDGE_ENCODER)"

# OI-W2-02 zero spill: paired reference through every SRC stage type and
# encoder profile, and pairing admission on every implicit transcode route.
.PHONY: check-dsd-transcode-pairing
check-dsd-transcode-pairing: all
	$(MAKE) -C test dsd_test_rate_pair$(EXEEXT)
	$(abs_builddir)/test/dsd_test_rate_pair$(EXEEXT) synthetic
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_transcode_pairing.py" \
	  --sox "$(abs_builddir)/src/sox"

# OI-PERF-01/02: block kernels against the scalar ones.
.PHONY: check-dsd-fir-batch
check-dsd-fir-batch: all
	$(MAKE) -C test dsd_test_fir_batch$(EXEEXT)
	"$(abs_builddir)/test/dsd_test_fir_batch$(EXEEXT)"

# OI-W10-16: a memory refusal at any claim leaves an existing output alone.
.PHONY: check-dsd-late-refusal
check-dsd-late-refusal: all
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_late_refusal.py" \
	  --source "$(abs_srcdir)" --build "$(abs_builddir)"

# OI-W2-02 phase 2: reference lane admission per effect class and output
# independence from --buffer, no external fixtures.
.PHONY: check-dsd-f64-threads
check-dsd-f64-threads: all
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_f64_threads.py" \
	  --sox "$(abs_builddir)/src/sox"

# OI-PREC-01: binary64 to every PCM output, and through the effects.
.PHONY: check-dsd-f64-outputs
check-dsd-f64-outputs: all
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_f64_outputs.py" \
	  --sox "$(abs_builddir)/src/sox"
EXTRA_DIST += tests/dsd/test_f64_outputs.py

# OI-W10-17: a job that fails or is stopped keeps the file it would replace.
.PHONY: check-dsd-output-replacement
check-dsd-output-replacement: all
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_output_replacement.py" \
	  --sox "$(abs_builddir)/src/sox"
EXTRA_DIST += tests/dsd/test_output_replacement.py

# OI-W7-03: a failed binary64 job reports the same for every thread count, and
# optional memory leaves what the job itself can still claim.
.PHONY: check-dsd-failure-reports check-dsd-mandatory-growth
check-dsd-failure-reports: all
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_failure_reports.py" \
	  --sox "$(abs_builddir)/src/sox"
check-dsd-mandatory-growth: all
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_mandatory_growth.py" \
	  --sox "$(abs_builddir)/src/sox"
.PHONY: check-dsd-standard-threads
check-dsd-standard-threads: all
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_standard_decode_threads.py" \
	  --sox "$(abs_builddir)/src/sox"
EXTRA_DIST += tests/dsd/test_failure_reports.py tests/dsd/test_mandatory_growth.py tests/dsd/test_standard_decode_threads.py

.PHONY: check-dsd-zero-spill-lane
check-dsd-zero-spill-lane: all
	$(MAKE) -C test dsd_test_sdm_lane$(EXEEXT)
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_zero_spill_lane.py" \
	  --sox "$(abs_builddir)/src/sox" --sdm-probe "$(abs_builddir)/test/dsd_test_sdm_lane$(EXEEXT)"
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_lane_warnings.py" \
	  --sox "$(abs_builddir)/src/sox"

EXTRA_DIST += tests/dsd/test_lane_warnings.py
EXTRA_DIST += tests/dsd/test_dst_general.py tests/dsd/test_resident_sweep.py tests/dsd/check_dsd_step.py tests/dsd/test_check_dsd_all.py

# Public rate count and ordinary floating WAV extent, no external fixtures.
.PHONY: check-dsd-short-rate
check-dsd-short-rate: all
	python3 "$(abs_srcdir)/tests/dsd/test_short_rate.py" --sox "$(abs_builddir)/src/sox"

# 2.0.0 certified resonators: exact certificate replay, independent bit-exact
# oracle and CLI provenance at DSD64/128. No music files needed.
.PHONY: check-dsd-resonator
check-dsd-resonator: all
	$(MAKE) -C test dsd_test_p10$(EXEEXT)
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_resonator.py" \
	  --src "$(abs_srcdir)/src" --sox "$(abs_builddir)/src/sox" \
	  --unit "$(abs_builddir)/test/dsd_test_p10$(EXEEXT)"

# Standalone loud-master acceptance; no dependency on historical receipts.
.PHONY: check-dsd-loud-encode
check-dsd-loud-encode: all
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_loud_encode.py" \
	  --sox "$(abs_builddir)/src/sox"

# Long-running loud guard regression, deliberately opt-in rather than part
# of the quick loud encode acceptance or unrelated legacy SoX tests.
.PHONY: check-dsd-loud-guard
check-dsd-loud-guard: all
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_loud_guard.py" \
	  --sox "$(abs_builddir)/src/sox"

# P00 and subsequent DSD phases use one runner and one named make target.
# The original 'make check' target is unchanged.
.PHONY: check-dsd
DSD_PHASE ?= P18
# Phase gates write receipts. Keep new runs outside the versioned historical
# evidence directory; callers may still choose a different location with
# DSD_RESULTS=... for comparison or archival qualification.
DSD_RESULTS ?= $(abs_builddir)/.dsd-check-results/$(DSD_PHASE)
DSD_STEP_INIT = python3 $(srcdir)/tests/dsd/check_dsd_step.py init "$(DSD_RESULTS)/steps"
DSD_STEP = python3 $(srcdir)/tests/dsd/check_dsd_step.py run "$(DSD_RESULTS)/steps"
DSD_STEP_SUMMARY = python3 $(srcdir)/tests/dsd/check_dsd_step.py summary "$(DSD_RESULTS)/steps"
check-dsd: all
	$(DSD_STEP_INIT)
	$(DSD_STEP) $(MAKE) check-dsd-destinations
	$(DSD_STEP) $(MAKE) check-dsd-sdm12
	$(DSD_STEP) $(MAKE) check-dsd-optimization
	$(DSD_STEP) $(MAKE) check-sdm-guard-policy
	@if ( test "$(DSD_PHASE)" = "P14" || ( test "$(DSD_PHASE)" = "P15" || ( test "$(DSD_PHASE)" = "P16" || test "$(DSD_PHASE)" = "P17" || test "$(DSD_PHASE)" = "P18" ) ) ); then \
	  $(DSD_STEP) $(MAKE) -C test dsd_test_p14$(EXEEXT); \
	fi
	@if ( test "$(DSD_PHASE)" = "P10" || ( test "$(DSD_PHASE)" = "P11" || test "$(DSD_PHASE)" = "P12" || ( test "$(DSD_PHASE)" = "P13" || ( test "$(DSD_PHASE)" = "P14" || ( test "$(DSD_PHASE)" = "P15" || ( test "$(DSD_PHASE)" = "P16" || test "$(DSD_PHASE)" = "P17" || test "$(DSD_PHASE)" = "P18" ) ) ) ) ) ); then \
	  $(DSD_STEP) $(MAKE) -C test dsd_test_p10$(EXEEXT) sox_p10_candidate$(EXEEXT); \
	fi
	@if test "$(DSD_PHASE)" = "P06" || test "$(DSD_PHASE)" = "P07" || test "$(DSD_PHASE)" = "P08" || test "$(DSD_PHASE)" = "P09" || ( test "$(DSD_PHASE)" = "P10" || ( test "$(DSD_PHASE)" = "P11" || test "$(DSD_PHASE)" = "P12" || ( test "$(DSD_PHASE)" = "P13" || ( test "$(DSD_PHASE)" = "P14" || ( test "$(DSD_PHASE)" = "P15" || ( test "$(DSD_PHASE)" = "P16" || test "$(DSD_PHASE)" = "P17" || test "$(DSD_PHASE)" = "P18" ) ) ) ) ) ); then \
	  $(DSD_STEP) python3 -c 'import mpmath, numpy, scipy'; \
	fi
	$(DSD_STEP) $(MAKE) -C test dsd_test_io$(EXEEXT)
	$(DSD_STEP) $(MAKE) -C test dsd_test_dff_writer$(EXEEXT)
	$(DSD_STEP) python3 $(srcdir)/tests/dsd/test_dst_general.py --sox $(abs_builddir)/src/sox
	@if test "$(DSD_PHASE)" = "P16" || test "$(DSD_PHASE)" = "P17" || test "$(DSD_PHASE)" = "P18"; then \
	  $(DSD_STEP) $(MAKE) -C test dsd_test_p16$(EXEEXT); \
	fi
	@if test "$(DSD_PHASE)" = "P17" || test "$(DSD_PHASE)" = "P18"; then \
	  $(DSD_STEP) $(MAKE) -C test dsd_test_p17$(EXEEXT); \
	fi
	@if test "$(DSD_PHASE)" = "P18"; then \
	  $(DSD_STEP) $(MAKE) -C test dsd_test_p18$(EXEEXT); \
	fi
	$(DSD_STEP) python3 $(srcdir)/tests/dsd/run.py --phase $(DSD_PHASE) --results $(DSD_RESULTS) --sox $(abs_builddir)/src/sox --probe $(abs_builddir)/test/dsd_test_io$(EXEEXT) --writer-unit $(abs_builddir)/test/dsd_test_dff_writer$(EXEEXT) --p10-unit $(abs_builddir)/test/dsd_test_p10$(EXEEXT) --p16-unit $(abs_builddir)/test/dsd_test_p16$(EXEEXT) --p17-unit $(abs_builddir)/test/dsd_test_p17$(EXEEXT) --p18-unit $(abs_builddir)/test/dsd_test_p18$(EXEEXT)
	@if test "$(DSD_PHASE)" = "P02" || test "$(DSD_PHASE)" = "P03" || test "$(DSD_PHASE)" = "P04" || test "$(DSD_PHASE)" = "P05" || test "$(DSD_PHASE)" = "P06" || test "$(DSD_PHASE)" = "P07" || test "$(DSD_PHASE)" = "P08" || test "$(DSD_PHASE)" = "P09" || ( test "$(DSD_PHASE)" = "P10" || ( test "$(DSD_PHASE)" = "P11" || test "$(DSD_PHASE)" = "P12" || ( test "$(DSD_PHASE)" = "P13" || ( test "$(DSD_PHASE)" = "P14" || ( test "$(DSD_PHASE)" = "P15" || ( test "$(DSD_PHASE)" = "P16" || test "$(DSD_PHASE)" = "P17" || test "$(DSD_PHASE)" = "P18" ) ) ) ) ) ); then \
	  $(DSD_STEP) $(MAKE) -C test dsd_test_dop_capacity$(EXEEXT); \
	  $(DSD_STEP) $(abs_builddir)/test/dsd_test_dop_capacity$(EXEEXT); \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_streaming.py \
	    --probe $(abs_builddir)/test/dsd_test_io$(EXEEXT) \
	    --sox $(abs_builddir)/src/sox \
	    --results $(DSD_RESULTS)/streaming; \
	fi
	@if test "$(DSD_PHASE)" = "P03" || test "$(DSD_PHASE)" = "P04" || test "$(DSD_PHASE)" = "P05" || test "$(DSD_PHASE)" = "P06" || test "$(DSD_PHASE)" = "P07" || test "$(DSD_PHASE)" = "P08" || test "$(DSD_PHASE)" = "P09" || ( test "$(DSD_PHASE)" = "P10" || ( test "$(DSD_PHASE)" = "P11" || test "$(DSD_PHASE)" = "P12" || ( test "$(DSD_PHASE)" = "P13" || ( test "$(DSD_PHASE)" = "P14" || ( test "$(DSD_PHASE)" = "P15" || ( test "$(DSD_PHASE)" = "P16" || test "$(DSD_PHASE)" = "P17" || test "$(DSD_PHASE)" = "P18" ) ) ) ) ) ); then \
	  $(DSD_STEP) $(MAKE) -C test dsd_test_seek_contract$(EXEEXT); \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_seek.py \
	    --probe $(abs_builddir)/test/dsd_test_seek_contract$(EXEEXT) \
	    --sox $(abs_builddir)/src/sox \
	    --results $(DSD_RESULTS)/seek; \
	fi
	@if test "$(DSD_PHASE)" = "P04" || test "$(DSD_PHASE)" = "P05" || test "$(DSD_PHASE)" = "P06" || test "$(DSD_PHASE)" = "P07" || test "$(DSD_PHASE)" = "P08" || test "$(DSD_PHASE)" = "P09" || ( test "$(DSD_PHASE)" = "P10" || ( test "$(DSD_PHASE)" = "P11" || test "$(DSD_PHASE)" = "P12" || ( test "$(DSD_PHASE)" = "P13" || ( test "$(DSD_PHASE)" = "P14" || ( test "$(DSD_PHASE)" = "P15" || ( test "$(DSD_PHASE)" = "P16" || test "$(DSD_PHASE)" = "P17" || test "$(DSD_PHASE)" = "P18" ) ) ) ) ) ); then \
	  $(DSD_STEP) $(MAKE) -C test dsd_test_layout$(EXEEXT); \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_layout.py \
	    --unit $(abs_builddir)/test/dsd_test_layout$(EXEEXT) \
	    --sox $(abs_builddir)/src/sox \
	    --results $(DSD_RESULTS)/layout; \
	fi
	@if test "$(DSD_PHASE)" = "P05" || test "$(DSD_PHASE)" = "P06" || test "$(DSD_PHASE)" = "P07" || test "$(DSD_PHASE)" = "P08" || test "$(DSD_PHASE)" = "P09" || ( test "$(DSD_PHASE)" = "P10" || ( test "$(DSD_PHASE)" = "P11" || test "$(DSD_PHASE)" = "P12" || ( test "$(DSD_PHASE)" = "P13" || ( test "$(DSD_PHASE)" = "P14" || ( test "$(DSD_PHASE)" = "P15" || ( test "$(DSD_PHASE)" = "P16" || test "$(DSD_PHASE)" = "P17" || test "$(DSD_PHASE)" = "P18" ) ) ) ) ) ); then \
	  $(DSD_STEP) $(MAKE) -C test dsd_test_plan$(EXEEXT); \
	  $(DSD_STEP) $(abs_builddir)/test/dsd_test_plan$(EXEEXT); \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_plan.py \
	    --sox $(abs_builddir)/src/sox \
	    --results $(DSD_RESULTS)/plan; \
	fi
	@if test "$(DSD_PHASE)" = "P06" || test "$(DSD_PHASE)" = "P07" || test "$(DSD_PHASE)" = "P08" || test "$(DSD_PHASE)" = "P09" || ( test "$(DSD_PHASE)" = "P10" || ( test "$(DSD_PHASE)" = "P11" || test "$(DSD_PHASE)" = "P12" || ( test "$(DSD_PHASE)" = "P13" || ( test "$(DSD_PHASE)" = "P14" || ( test "$(DSD_PHASE)" = "P15" || ( test "$(DSD_PHASE)" = "P16" || test "$(DSD_PHASE)" = "P17" || test "$(DSD_PHASE)" = "P18" ) ) ) ) ) ); then \
	  $(DSD_STEP) $(MAKE) -C test dsd_test_decode$(EXEEXT); \
	  $(DSD_STEP) $(abs_builddir)/test/dsd_test_decode$(EXEEXT); \
	  $(DSD_STEP) $(MAKE) -C test dsd_test_decode_faults$(EXEEXT); \
	  $(DSD_STEP) $(abs_builddir)/test/dsd_test_decode_faults$(EXEEXT); \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_decode.py \
	    --unit $(abs_builddir)/test/dsd_test_decode$(EXEEXT) \
	    --results $(DSD_RESULTS)/scalar; \
	fi

	@if test "$(DSD_PHASE)" = "P07" || test "$(DSD_PHASE)" = "P08" || test "$(DSD_PHASE)" = "P09" || ( test "$(DSD_PHASE)" = "P10" || ( test "$(DSD_PHASE)" = "P11" || test "$(DSD_PHASE)" = "P12" || ( test "$(DSD_PHASE)" = "P13" || ( test "$(DSD_PHASE)" = "P14" || ( test "$(DSD_PHASE)" = "P15" || ( test "$(DSD_PHASE)" = "P16" || test "$(DSD_PHASE)" = "P17" || test "$(DSD_PHASE)" = "P18" ) ) ) ) ) ); then \
	  $(DSD_STEP) $(MAKE) -C test dsd_test_p07$(EXEEXT); \
	  $(DSD_STEP) $(abs_builddir)/test/dsd_test_p07$(EXEEXT); \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_p07.py \
	    --sox $(abs_builddir)/src/sox \
	    --results $(DSD_RESULTS)/integration; \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_p07_output_failures.py \
	    --sox $(abs_builddir)/src/sox \
	    --results $(DSD_RESULTS)/output-errors; \
	  $(DSD_STEP) $(MAKE) -C test dsd_test_p07_reference$(EXEEXT); \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_p07_reference.py \
	    --unit $(abs_builddir)/test/dsd_test_p07_reference$(EXEEXT) \
	    --results $(DSD_RESULTS)/numeric; \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_p07_composite.py \
	    --unit $(abs_builddir)/test/dsd_test_p07_reference$(EXEEXT) \
	    --results $(DSD_RESULTS)/numeric; \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_p07_impulse.py \
	    --unit $(abs_builddir)/test/dsd_test_p07_reference$(EXEEXT) \
	    --results $(DSD_RESULTS)/numeric; \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_p07_public_rate.py \
	    --sox $(abs_builddir)/src/sox; \
	fi

	@if test "$(DSD_PHASE)" = "P08" || test "$(DSD_PHASE)" = "P09" || ( test "$(DSD_PHASE)" = "P10" || ( test "$(DSD_PHASE)" = "P11" || test "$(DSD_PHASE)" = "P12" || ( test "$(DSD_PHASE)" = "P13" || ( test "$(DSD_PHASE)" = "P14" || ( test "$(DSD_PHASE)" = "P15" || ( test "$(DSD_PHASE)" = "P16" || test "$(DSD_PHASE)" = "P17" || test "$(DSD_PHASE)" = "P18" ) ) ) ) ) ); then \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_p08.py \
	    --sox $(abs_builddir)/src/sox \
	    --results $(DSD_RESULTS)/integration; \
	fi

# P00 distributable design/test inputs (generated raw runs live in the continuation archive).
	@if test "$(DSD_PHASE)" = "P09" || ( test "$(DSD_PHASE)" = "P10" || ( test "$(DSD_PHASE)" = "P11" || test "$(DSD_PHASE)" = "P12" || ( test "$(DSD_PHASE)" = "P13" || ( test "$(DSD_PHASE)" = "P14" || ( test "$(DSD_PHASE)" = "P15" || ( test "$(DSD_PHASE)" = "P16" || test "$(DSD_PHASE)" = "P17" || test "$(DSD_PHASE)" = "P18" ) ) ) ) ) ); then \
	  $(DSD_STEP) $(MAKE) -C test dsd_test_p09$(EXEEXT); \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_p09.py \
	    --unit $(abs_builddir)/test/dsd_test_p09$(EXEEXT) \
	    --results $(DSD_RESULTS)/unit; \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/reference/analysis-v1/verify.py \
	    --results $(DSD_RESULTS)/numeric; \
	fi

	@if ( test "$(DSD_PHASE)" = "P11" || test "$(DSD_PHASE)" = "P12" || ( test "$(DSD_PHASE)" = "P13" || ( test "$(DSD_PHASE)" = "P14" || ( test "$(DSD_PHASE)" = "P15" || ( test "$(DSD_PHASE)" = "P16" || test "$(DSD_PHASE)" = "P17" || test "$(DSD_PHASE)" = "P18" ) ) ) ) ); then \
	  $(DSD_STEP) $(MAKE) -C test dsd_test_host_isa$(EXEEXT) dsd_test_p11$(EXEEXT); \
	  $(DSD_STEP) $(abs_builddir)/test/dsd_test_host_isa$(EXEEXT) --self-test; \
	  $(DSD_STEP) $(abs_builddir)/test/dsd_test_host_isa$(EXEEXT) --tiers >/dev/null; \
	  $(DSD_STEP) $(abs_builddir)/test/dsd_test_p11$(EXEEXT); \
	  if test "$(DSD_PHASE)" = "P11"; then \
	    tiers=$$($(DSD_STEP) $(abs_builddir)/test/dsd_test_host_isa$(EXEEXT) --tiers); \
	    p11_tiers=scalar; \
	    case " $$tiers " in *" sse2 "*) p11_tiers="$$p11_tiers sse2";; esac; \
	    case " $$tiers " in *" avx1 "*) p11_tiers="$$p11_tiers avx1";; esac; \
	    $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_p11_numeric.py \
	      --phase P11 --tiers $$p11_tiers \
	      --unit $(abs_builddir)/test/dsd_test_p11$(EXEEXT) \
	      --results $(DSD_RESULTS)/numeric; \
	  fi; \
	fi

# P12: execute only host-supported tiers. Always build and audit ISA objects;
# the host probe fails when the CPU can run a tier but the build cannot.
	@if test "$(DSD_PHASE)" = "P12"; then \
	  tiers=$$($(DSD_STEP) $(abs_builddir)/test/dsd_test_host_isa$(EXEEXT) --tiers); \
	  p12_tiers=$${tiers% avx512}; \
	  channels="scalar"; \
	  case " $$tiers " in *" avx2 "*) channels="scalar avx2";; esac; \
	  $(DSD_STEP) $(MAKE) -C test dsd_test_p12_bounds$(EXEEXT); \
	  $(DSD_STEP) $(abs_builddir)/test/dsd_test_p12_bounds$(EXEEXT); \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_p11_integration.py \
	    --phase P12 --tiers $$p12_tiers \
	    --sox $(abs_builddir)/src/sox \
	    --candidate $(abs_builddir)/test/sox_p10_candidate \
	    --results $(DSD_RESULTS)/forced-cli; \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_p12_channels.py \
	    --tiers $$channels \
	    --sox $(abs_builddir)/src/sox \
	    --candidate $(abs_builddir)/test/sox_p10_candidate \
	    --results $(DSD_RESULTS)/channels; \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_p11_numeric.py \
	    --phase P12 --tiers $$p12_tiers \
	    --unit $(abs_builddir)/test/dsd_test_p11$(EXEEXT) \
	    --results $(DSD_RESULTS)/cross-isa; \
	  if grep -q '^#define HAVE_DSD_AVX2 1' $(abs_builddir)/src/soxconfig.h; then \
	    $(DSD_STEP) python3 $(srcdir)/tests/dsd/check_p12_isa.py \
	      --build-root $(abs_builddir) --results $(DSD_RESULTS)/isa; \
	  elif grep -q '^#define HAVE_DSD_AVX1 1' $(abs_builddir)/src/soxconfig.h; then \
	    echo 'SKIP P12 AVX2 object ISA audit: compiler did not build tier'; \
	    $(DSD_STEP) python3 $(srcdir)/tests/dsd/check_p11_isa.py \
	      --build-root $(abs_builddir) --results $(DSD_RESULTS)/isa; \
	  else \
	    echo 'SKIP P12 x86 SIMD object ISA audit: compiler did not build tiers'; \
	  fi; \
	fi

# P13: retain mocked CPUID and static ISA audits even without AVX-512F.
# The P12/P13 test binaries report SKIP only for unavailable executable tiers.
# A test failure on an executable tier is never treated as a skip.
	@if ( test "$(DSD_PHASE)" = "P13" || ( test "$(DSD_PHASE)" = "P14" || ( test "$(DSD_PHASE)" = "P15" || ( test "$(DSD_PHASE)" = "P16" || test "$(DSD_PHASE)" = "P17" || test "$(DSD_PHASE)" = "P18" ) ) ) ); then \
	  tiers=$$($(DSD_STEP) $(abs_builddir)/test/dsd_test_host_isa$(EXEEXT) --tiers); \
	  channels="scalar"; \
	  case " $$tiers " in *" avx2 "*) channels="$$channels avx2";; esac; \
	  case " $$tiers " in *" avx512 "*) channels="$$channels avx512";; esac; \
	  $(DSD_STEP) $(MAKE) -C test dsd_test_p12_bounds$(EXEEXT) dsd_test_p13$(EXEEXT); \
	  $(DSD_STEP) $(abs_builddir)/test/dsd_test_p12_bounds$(EXEEXT); \
	  $(DSD_STEP) $(abs_builddir)/test/dsd_test_p13$(EXEEXT); \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_p11_integration.py \
	    --phase P13 --tiers $$tiers \
	    --sox $(abs_builddir)/src/sox \
	    --candidate $(abs_builddir)/test/sox_p10_candidate \
	    --results $(DSD_RESULTS)/forced-cli; \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_p12_channels.py \
	    --phase P13 --tiers $$channels \
	    --sox $(abs_builddir)/src/sox \
	    --candidate $(abs_builddir)/test/sox_p10_candidate \
	    --results $(DSD_RESULTS)/channels; \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_p11_numeric.py \
	    --phase P13 --tiers $$tiers \
	    --unit $(abs_builddir)/test/dsd_test_p11$(EXEEXT) \
	    --results $(DSD_RESULTS)/cross-isa; \
	  if grep -q '^#define HAVE_DSD_AVX512 1' $(abs_builddir)/src/soxconfig.h; then \
	    $(DSD_STEP) python3 $(srcdir)/tests/dsd/check_p13_isa.py \
	      --build-root $(abs_builddir) --results $(DSD_RESULTS)/isa; \
	  elif grep -q '^#define HAVE_DSD_AVX2 1' $(abs_builddir)/src/soxconfig.h; then \
	    echo 'SKIP P13 AVX-512F object ISA audit: compiler did not build tier'; \
	    $(DSD_STEP) python3 $(srcdir)/tests/dsd/check_p12_isa.py \
	      --build-root $(abs_builddir) --results $(DSD_RESULTS)/isa; \
	  elif grep -q '^#define HAVE_DSD_AVX1 1' $(abs_builddir)/src/soxconfig.h; then \
	    echo 'SKIP P13 AVX2/AVX-512F object ISA audits: compiler did not build tiers'; \
	    $(DSD_STEP) python3 $(srcdir)/tests/dsd/check_p11_isa.py \
	      --build-root $(abs_builddir) --results $(DSD_RESULTS)/isa; \
	  else \
	    echo 'SKIP P13 x86 SIMD object ISA audit: compiler did not build tiers'; \
	  fi; \
	fi

# P14's independent native-bit, final-report, and digital-filter tests.
	@if ( test "$(DSD_PHASE)" = "P14" || ( test "$(DSD_PHASE)" = "P15" || ( test "$(DSD_PHASE)" = "P16" || test "$(DSD_PHASE)" = "P17" || test "$(DSD_PHASE)" = "P18" ) ) ); then \
	  $(DSD_STEP) $(MAKE) -C test dsd_test_p14$(EXEEXT); \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_p14.py \
	    --sox $(abs_builddir)/src/sox \
	    --unit $(abs_builddir)/test/dsd_test_p14$(EXEEXT) \
	    --candidate $(abs_builddir)/test/sox_p10_candidate$(EXEEXT) \
	    --results $(DSD_RESULTS)/report; \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_p14_numeric.py \
	    --sox $(abs_builddir)/src/sox \
	    --unit $(abs_builddir)/test/dsd_test_p14$(EXEEXT) \
	    --results $(DSD_RESULTS)/numeric-p14; \
	fi

# P15 is not a pass-through phase. Inherit all P00-P14 executable gates and
# add the release/default/alias compatibility smoke suite.
	@if test "$(DSD_PHASE)" = "P15"; then \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_p15.py \
	    --sox $(abs_builddir)/src/sox \
	    --results $(DSD_RESULTS)/release; \
	fi


# P16: real native packed input gate. P15 is operator-authorized and stays
# source-bound; P16 may inherit P00-P14 tests but cannot rewrite its receipts.
	@if ( test "$(DSD_PHASE)" = "P16" || test "$(DSD_PHASE)" = "P17" || test "$(DSD_PHASE)" = "P18" ); then \
	  tiers=$$($(DSD_STEP) $(abs_builddir)/test/dsd_test_host_isa$(EXEEXT) --tiers); \
	  p16_tiers=scalar; \
	  case " $$tiers " in *" avx2 "*) p16_tiers="scalar avx2";; esac; \
	  $(DSD_STEP) $(MAKE) -C test dsd_test_p16$(EXEEXT); \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_p16.py \
	    --tiers $$p16_tiers \
	    --sox $(abs_builddir)/src/sox \
	    --unit $(abs_builddir)/test/dsd_test_p16$(EXEEXT) \
	    --results $(DSD_RESULTS)/integration; \
	fi


# P17: experimental high-rate DSP only. The P16 gate above remains inherited;
# this tests strict descriptor/SDM qualification and finite packed parity.
	@if test "$(DSD_PHASE)" = "P17" || test "$(DSD_PHASE)" = "P18"; then \
	  tiers=$$($(DSD_STEP) $(abs_builddir)/test/dsd_test_host_isa$(EXEEXT) --tiers); \
	  $(DSD_STEP) $(MAKE) -C test dsd_test_p17$(EXEEXT); \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/generate_p17_profiles.py --check; \
	  $(DSD_STEP) python3 $(srcdir)/tests/dsd/test_p17_numeric.py \
	    --host-tiers $$tiers \
	    --unit $(abs_builddir)/test/dsd_test_p17$(EXEEXT) \
	    --results $(DSD_RESULTS)/numeric-p17; \
	fi
	$(DSD_STEP_SUMMARY)

EXTRA_DIST += tests/dsd/check_dsd_step.py tests/dsd/test_check_dsd_all.py
EXTRA_DIST += \
  docs/dsd/BASELINE.md docs/dsd/DSD_DESIGN.md docs/dsd/DSD_HANDOFF.md \
  docs/dsd/IMPLEMENTATION_PLAN.md docs/dsd/README.md docs/dsd/evidence/README.md \
  docs/dsd/evidence/autoreconf.log docs/dsd/evidence/build.log docs/dsd/evidence/candidate_filter_coefficients.npz \
  docs/dsd/evidence/configure.log docs/dsd/evidence/environment.json docs/dsd/evidence/filter_feasibility.json \
  docs/dsd/evidence/make-check.log docs/dsd/evidence/probe_filters.py docs/dsd/evidence/probe_io.c \
  docs/dsd/evidence/probe_remodulation.py docs/dsd/evidence/probe_sdm.c docs/dsd/evidence/remodulation_level.json \
  docs/dsd/evidence/replay_sdm_probe.py docs/dsd/evidence/reproduce.py docs/dsd/evidence/reproductions.json \
  docs/dsd/evidence/sdm_short_stress.json docs/dsd/handoffs/P00.md docs/dsd/handoffs/P00_CHECKPOINT.txt \
  docs/dsd/phase_manifest.json docs/dsd/sows/P00.md docs/dsd/sows/P01.md \
  docs/dsd/sows/P02.md docs/dsd/sows/P03.md docs/dsd/sows/P04.md \
  docs/dsd/sows/P05.md docs/dsd/sows/P06.md docs/dsd/sows/P07.md \
  docs/dsd/sows/P08.md docs/dsd/sows/P09.md docs/dsd/sows/P10.md \
  docs/dsd/sows/P11.md docs/dsd/sows/P12.md docs/dsd/sows/P13.md \
  docs/dsd/sows/P14.md docs/dsd/sows/P15.md docs/dsd/sows/P16.md \
  docs/dsd/sows/P17.md docs/dsd/sows/P18.md tests/dsd/README.md \
  tests/dsd/bench.py tests/dsd/fixtures/block_minus_1.dsf tests/dsd/fixtures/block_plus_1.dsf \
  tests/dsd/fixtures/dop_stereo_1.pcm24le tests/dsd/fixtures/dop_stereo_15.pcm24le tests/dsd/fixtures/dop_stereo_16.pcm24le \
  tests/dsd/fixtures/dop_stereo_17.pcm24le tests/dsd/fixtures/dop_stereo_32.pcm24le tests/dsd/fixtures/dop_stereo_33.pcm24le \
  tests/dsd/fixtures/empty.dsf tests/dsd/fixtures/five_16.dff tests/dsd/fixtures/five_96.dsf \
  tests/dsd/fixtures/four_16.dff tests/dsd/fixtures/manifest.json tests/dsd/fixtures/mono_128_manf.dff \
  tests/dsd/fixtures/mono_16.dff tests/dsd/fixtures/mono_16.wsd tests/dsd/fixtures/mono_32_dop.dsf \
  tests/dsd/fixtures/mono_9.dff tests/dsd/fixtures/mono_96.dsf tests/dsd/fixtures/msb_stereo_96.dsf \
  tests/dsd/fixtures/nine.dsf tests/dsd/fixtures/one.dsf tests/dsd/fixtures/one_cluster.dff \
  tests/dsd/fixtures/pcm_sine_352800.wav tests/dsd/fixtures/pcm_sine_705600.wav tests/dsd/fixtures/pcm_sine_88200.wav \
  tests/dsd/fixtures/seven.dsf tests/dsd/fixtures/six_16.dff tests/dsd/fixtures/six_96.dsf \
  tests/dsd/fixtures/stereo_128.dff tests/dsd/fixtures/stereo_32.wsd tests/dsd/fixtures/stereo_96.dsf \
  tests/dsd/fixtures/type4_quad_96.dsf tests/dsd/fixtures/type5_quad_96.dsf tests/dsd/measure.py \
  tests/dsd/reference/__init__.py tests/dsd/reference/fixtures.py tests/dsd/reference/metrology.py \
  tests/dsd/reference/verify.py tests/dsd/run.py tests/dsd/test_io.c \
  tests/dsd/test_dff_writer.c tests/dsd/reference/writer.py \
  tests/dsd/fixtures/p01_writer_vectors.json tests/dsd/bench_dff.py \
  docs/dsd/handoffs/P01.md docs/dsd/handoffs/P01_CHECKPOINT.md \
  tests/dsd/BENCHMARKING.md tests/dsd/benchprep.sh \
  tests/dsd/test_streaming.py tests/dsd/test_dop_capacity.c \
  tests/dsd/bench_read_p02.py docs/dsd/handoffs/P02.md \
  docs/dsd/handoffs/P02_CHECKPOINT.md \
  docs/dsd/SEEK_CONTRACT.md docs/dsd/handoffs/P03.md \
  docs/dsd/handoffs/P03_CHECKPOINT.md \
  tests/dsd/test_seek.py tests/dsd/test_seek_contract.c

# P04 independent channel-identity evidence and documentation.
EXTRA_DIST += \
  docs/dsd/LAYOUT_CONTRACT.md docs/dsd/handoffs/P04.md \
  docs/dsd/handoffs/P04_CHECKPOINT.md \
  tests/dsd/test_layout.py tests/dsd/test_layout.c \
  tests/dsd/fixtures/p04/manifest.json \
  tests/dsd/fixtures/p04/p04_ambiguous.dff \
  tests/dsd/fixtures/p04/p04_context.dff \
  tests/dsd/fixtures/p04/p04_five_lsco3.dff \
  tests/dsd/fixtures/p04/p04_mono_unmasked.wav \
  tests/dsd/fixtures/p04/p04_opaque_assignment.wsd \
  tests/dsd/fixtures/p04/p04_quad_unmasked.wav \
  tests/dsd/fixtures/p04/p04_six_lsco4.dff \
  tests/dsd/fixtures/p04/p04_stereo_masked.wav \
  tests/dsd/fixtures/p04/p04_stereo_lsco0.dff \
  tests/dsd/fixtures/p04/p04_stereo_side_masked.wav \
  tests/dsd/fixtures/p04/p04_stereo_unmasked.wav \
  tests/dsd/fixtures/p04/p04_stereo_unsupported_mask.wav \
  tests/dsd/fixtures/p04/p04_swap_lsco.dff \
  tests/dsd/fixtures/p04/p04_type5_standard.dff

# P05 preflight fixture generators, numeric/unit tests and human handoff.
EXTRA_DIST += docs/dsd/sows/P05.md docs/dsd/handoffs/P05.md \
  tests/dsd/test_plan.c tests/dsd/test_plan.py tests/dsd/bench_plan.py

# Round briefs: the instructions dispatched per phase and correction.
EXTRA_DIST += docs/dsd/briefs/P00a-corrective.md \
  docs/dsd/briefs/P01.md \
  docs/dsd/briefs/P02.md \
  docs/dsd/briefs/P03.md \
  docs/dsd/briefs/P04.md \
  docs/dsd/briefs/P05.md \
  docs/dsd/briefs/hotfix-p02-dff-read.md

# P02 DFF read hotfix: equivalence check, targeted bench and handoff.
EXTRA_DIST += tests/dsd/bench_hotfix_dff.py \
  tests/dsd/check_hotfix_equivalence.py \
  docs/dsd/handoffs/P02_DFF_READ_HOTFIX.md

# P06 private scalar reconstruction certification, fixtures and benchmarks.
EXTRA_DIST += src/dsd_packed.h src/dsd_packed.c
EXTRA_DIST += src/dsd_coeffs.h src/dsd_decode.h src/dsd_kernels.h \
  tests/dsd/generate_coeffs.py tests/dsd/certify_filters.py \
  tests/dsd/test_decode.c tests/dsd/test_decode.py tests/dsd/test_edge.c tests/dsd/test_owner_edge.py tests/dsd/test_edge_extended.py tests/dsd/test_edge_comparator.py tests/dsd/test_short_rate.py \
  tests/dsd/bench_decode.py tests/dsd/test_decode_faults.c tests/dsd/reference/p06_coefficients.json \
  docs/dsd/handoffs/P06.md
EXTRA_DIST += docs/dsd/briefs/P07.md

# P07 public decoder and explicit conversion integration evidence.
EXTRA_DIST += src/rate_internal.h src/dsd_public.c src/dsdpcm.c \
  tests/dsd/test_p07.c tests/dsd/test_p07.py tests/dsd/test_p07_output_failures.py tests/dsd/bench_p06_hotfix.py \
  tests/dsd/test_p07_reference.c tests/dsd/test_p07_reference.py \
  tests/dsd/test_p07_composite.py tests/dsd/test_p07_impulse.py tests/dsd/test_p07_public_rate.py tests/dsd/bench_p07.py \
  docs/dsd/handoffs/P06_READ_HOTFIX_CHECKPOINT.md \
  docs/dsd/handoffs/P07.md \
  docs/dsd/handoffs/P06_READ_HOTFIX.md

# OI-TST-13: long 705to48_high case; UNRUN until its control exists.
EXTRA_DIST += tests/dsd/p07_long_control.py tests/dsd/results/P07/numeric/public-rate-long.json

# P08 automatic graph and pre-combiner domain boundaries.
EXTRA_DIST += tests/dsd/test_p08.py tests/dsd/bench_p08_adapter.py docs/dsd/handoffs/P08.md

# P09 exact-rate registry, immutable analysis reference, tests and handoff.
EXTRA_DIST += tests/dsd/test_p09.c tests/dsd/test_p09.py \
  tests/dsd/reference/p09_original_coefficients.json \
  tests/dsd/reference/analysis-v1/README.md tests/dsd/reference/analysis-v1/generate.py \
  tests/dsd/reference/analysis-v1/analyze.py tests/dsd/reference/analysis-v1/verify.py \
  tests/dsd/reference/analysis-v1/measure_candidates.py \
  tests/dsd/reference/analysis-v1/manifest.json tests/dsd/reference/analysis-v1/SHA256SUMS.txt \
  tests/dsd/reference/analysis-v1/fir-2822400.f64le \
  tests/dsd/reference/analysis-v1/fir-5644800.f64le \
  tests/dsd/reference/analysis-v1/fir-11289600.f64le \
  docs/dsd/handoffs/P09.md docs/dsd/handoffs/P09_CHECKPOINT.md
EXTRA_DIST += tests/dsd/bench_p09.py
EXTRA_DIST += docs/dsd/briefs/P09_brief.md tests/dsd/sanitize_p09_results.py

# P10 fail-closed composite candidate and executable qualification evidence.
EXTRA_DIST += tests/dsd/test_p10.c tests/dsd/test_p10.py \
  tests/dsd/p10_candidate_cli.c tests/dsd/p10_pcmdsd_production.c \
  tests/dsd/p10_sdm_private.c tests/dsd/p10_sdm_private.h tests/dsd/check_p10_portable_link.py \
  tests/dsd/generate_p10_coeffs.py \
  tests/dsd/p10_corpus.py tests/dsd/qualify_p10.py \
  tests/dsd/reference/p10_prefilters.json tests/dsd/reference/p10_guards.json \
  docs/dsd/handoffs/P10.md docs/dsd/briefs/P10_brief.md

EXTRA_DIST += tests/dsd/soak_p10.py tests/dsd/bench_p10.py \
  tests/dsd/corroborate_p10.py

EXTRA_DIST += tests/dsd/test_p10_qualification.py

EXTRA_DIST += tests/dsd/generate_p10_profiles.py tests/dsd/reference/p10_profiles.json \
  tests/dsd/results/P10/certificate-input.json

EXTRA_DIST += tests/dsd/bench_p10_kernel_control.py

# P10 corrective: evidence classification, independent stage measurements and
# a versioned *negative* profile record. These are not release activation gates.
EXTRA_DIST += docs/dsd/handoffs/P10_CORRECTIVE.md \
  docs/dsd/handoffs/P10_CORRECTIVE_CHECKPOINT.md \
  tests/dsd/reference/p10_soak_nominal_v2.json \
  tests/dsd/reference/p10_profiles_corrective.json \
  tests/dsd/verify_p10_corrective.py \
  tests/dsd/replay_p10_numeric_bits.py \
  tests/dsd/sanitize_p10_corrective.py \
  tests/dsd/qualify_p10_corrective.py \
  tests/dsd/test_p10_corrective_qualification.py \
  tests/dsd/generate_p10_corrective_profiles.py

# P10 revalidation: executable receipt coverage and source-quantization audit.
EXTRA_DIST += tests/dsd/test_p10_soak_receipts.py \
  tests/dsd/test_p10_fixture_rounding.c \
  docs/dsd/handoffs/P10_REVALIDATION.md \
  docs/dsd/handoffs/P10_REVALIDATION_CHECKPOINT.md

# P10 release-gate measurement on material this project did not generate. The
# corpus audio itself is not distributed; only the driver and its analyser.
EXTRA_DIST += tests/dsd/corpus_realworld.py \
  tests/dsd/dsd_windows.py tests/dsd/corpus_pcm.py \
  tests/dsd/test_p10_pcm.py

# P10 independent release gate ratification (versioned; historical corrective
# receipts/certificates remain frozen). No source audio is distributed.
EXTRA_DIST += docs/dsd/handoffs/P10_RATIFICATION.md \
  docs/dsd/handoffs/P10_RATIFICATION_WORKLOG.md \
  tests/dsd/reference/p10_ratification_criteria.json \
  tests/dsd/ratify_p10_gates.py \
  tests/dsd/qualify_p10_ratification.py \
  tests/dsd/test_p10_ratification.py \
  docs/dsd/handoffs/P10_HOTFIX.md \
  docs/dsd/handoffs/P10_HOTFIX_CHECKPOINT.md

# P10 explicit reviewer closeout; positive certification and verifier are
# separate from historical negative receipts and P15 default activation.
EXTRA_DIST += docs/dsd/handoffs/P10_ADJUDICATION.md \
  docs/dsd/handoffs/P10_ADJUDICATION_WORKLOG.md \
  tests/dsd/check_p10_certification.py \
  tests/dsd/results/P10_certification_2026-10-11/certification.json \
  tests/dsd/results/P10_certification_2026-10-11/README.md \
  docs/dsd/handoffs/P10_ADJUDICATION_SHA256SUMS.txt

# P11 per-context dispatch, frozen cross-ISA qualifications, runnable ISA
# isolation and host-specific throughput characterization.
EXTRA_DIST += \
  docs/dsd/handoffs/P11.md docs/dsd/handoffs/P11_CHECKPOINT.md \
  tests/dsd/test_sdm_auto.c tests/dsd/test_p11.c tests/dsd/test_p11_numeric.py \
  tests/dsd/test_p11_integration.py tests/dsd/test_p11_p10_regression.py \
  tests/dsd/check_p11_isa.py tests/dsd/test_check_p11_isa.py tests/dsd/bench_p11.py \
  tests/dsd/bench_p11_e2e.py
EXTRA_DIST += tests/dsd/sanitize_p11_results.py
EXTRA_DIST += tests/dsd/qualify_p11_avx1_emulator.py

# P12 independently forceable AVX2, numerical tests and ISA evidence.
EXTRA_DIST += docs/dsd/handoffs/P12.md docs/dsd/handoffs/P12_CHECKPOINT.md \
  src/dsd_kernels_avx2.c tests/dsd/check_p12_isa.py \
  tests/dsd/test_p12_bounds.c tests/dsd/test_p12_channels.py \
  tests/dsd/bench_p12_matrix.py tests/dsd/sanitize_p12_results.py

# P13 AVX-512F baseline, numeric/guard/ISA tests and host-bound matrix.
EXTRA_DIST += docs/dsd/handoffs/P13.md docs/dsd/handoffs/P13_CHECKPOINT.md \
  src/dsd_kernels_avx512.c tests/dsd/test_p13.c \
  tests/dsd/check_p13_isa.py tests/dsd/test_clang_avx512_policy.py tests/dsd/bench_p13_matrix.py

# P14 observational native statistics and versioned report contract.
EXTRA_DIST += docs/dsd/handoffs/P14.md docs/dsd/handoffs/P14_CHECKPOINT.md \
  docs/dsd/handoffs/P14_CORRECTIVE.md \
  docs/dsd/handoffs/P14_CORRECTIVE_CHECKPOINT.md \
  tests/dsd/test_p14.c \
  tests/dsd/test_p14.py tests/dsd/test_p14_numeric.py \
  tests/dsd/bench_p14.py tests/dsd/reference/p14_report_schema_v1.json \
  tests/dsd/reference/p14_report_golden.json


# Legacy SDM policy: no external research fixtures or nonstandard Python modules.
.PHONY: check-dsd-destinations
check-dsd-destinations: all
	python3 $(srcdir)/tests/dsd/test_destinations.py --sox $(abs_builddir)/src/sox$(EXEEXT)
EXTRA_DIST += tests/dsd/test_destinations.py \
  tests/dsd/check_edge_neon_contract.py \
  tests/dsd/check_legacy_sdm_portable.sh

.PHONY: check-sdm-guard-policy
check-sdm-guard-policy: all
	python3 $(srcdir)/tests/dsd/test_legacy_sdm_guard_policy.py --sox $(abs_builddir)/src/sox$(EXEEXT)
	python3 $(srcdir)/tests/dsd/test_legacy_sdm_f32_input.py --sox $(abs_builddir)/src/sox$(EXEEXT)
EXTRA_DIST += tests/dsd/test_legacy_sdm_guard_policy.py \
  tests/dsd/test_legacy_sdm_f32_input.py \
  tests/dsd/bench_legacy_sdm_avx.py \
  docs/dsd/LEGACY_SDM_GUARD_POLICY.md

# Non-phase performance investigation; no production policy or DSP changes.
EXTRA_DIST += tests/dsd/profile_decode.py tests/dsd/test_perf_measurements.py \
  docs/dsd/PERFORMANCE_INVESTIGATION_2026-10-12.md

.PHONY: check-dsd-optimization
check-dsd-optimization: all
	$(MAKE) -C test dsd_test_decode_optimization$(EXEEXT)
	$(abs_builddir)/test/dsd_test_decode_optimization$(EXEEXT) scalar

# Decoder optimization measurements; production policy remains unchanged.
EXTRA_DIST += tests/dsd/bench_decode_optimization.py

# P15 release qualification and migration (source-only continuation).
EXTRA_DIST += docs/dsd/handoffs/P15.md docs/dsd/handoffs/P15_CHECKPOINT.md \
  docs/dsd/QUALIFICATION.md docs/dsd/MIGRATION_P15.md \
  docs/dsd/P15_RELEASE_NOTES.md tests/dsd/test_p15.py \
  tests/dsd/p15_release_manifest.py

# P15 closeout is an adjudication of retained source-bound receipts, not a
# qualification bit or automatic-default migration.
EXTRA_DIST += docs/dsd/handoffs/P15_CLOSEOUT_ADJUDICATION_2026-10-14.md \
  docs/dsd/handoffs/P15_CLOSEOUT_CHECKPOINT_2026-10-14.md \
  tests/dsd/p15_closeout_review.py tests/dsd/test_p15_closeout_review.py \
  tests/dsd/results/P15_closeout_adjudication_2026-10-14/review.json \
  tests/dsd/results/P15_closeout_adjudication_2026-10-14/preservation.json

# The retired P15-R3/v2 reconstruction target is no longer applicable to
# the unified decoder (owner D7, main e301af6b). Historical receipts remain.
EXTRA_DIST += docs/dsd/handoffs/P15_R3_RECONSTRUCTION_POLICY_HANDOFF.md \
  docs/dsd/handoffs/P15_R3_RECONSTRUCTION_POLICY_CHECKPOINT.md \
  tests/dsd/generate_p15_r3_coeffs.py tests/dsd/certify_p15_r3_filters.py \
  tests/dsd/bench_p15_r3_local.py \
  tests/dsd/reference/p15_r3_coefficients.json \
  tests/dsd/results/P15_R3/numeric/fir-certificate.json \
  tests/dsd/results/P15_R3/numeric/finite-and-isa.json \
  tests/dsd/results/P15_R3/numeric/src-sampled-holdouts.json \
  tests/dsd/results/P15_R3/integration/selection-and-audio.json \
  tests/dsd/results/P15_R3/regression/cli-qualification.json \
  tests/dsd/results/P15_R3/performance/local-unmatched-development-benchmark.json \
  tests/dsd/results/P15_R3/preservation.json

# P16 additive native-packed contract, probes and paired end-to-end benchmark.
EXTRA_DIST += src/dsd_packed.h src/dsd_packed.c tests/dsd/test_p16.c \
  tests/dsd/test_p16.py tests/dsd/bench_p16.py docs/dsd/handoffs/P16.md

# P17 private research candidates and source-bound qualification records.
EXTRA_DIST += src/sdm_p17_candidates.h tests/dsd/test_p17.c \
  tests/dsd/generate_p17_profiles.py tests/dsd/reference/p17_profiles.json \
  tests/dsd/test_p17_numeric.py tests/dsd/bench_p17.py \
  docs/dsd/handoffs/P17.md

# P18 closed capability release machinery and synthetic reference fixtures.
EXTRA_DIST += tests/dsd/test_f64_threads.py tests/dsd/check_worker_topology.py
EXTRA_DIST += tests/dsd/test_late_refusal.py
EXTRA_DIST += tests/dsd/test_fir_batch.c
EXTRA_DIST += tests/dsd/test_p18.c tests/dsd/test_p18.py \
  docs/dsd/handoffs/P18.md docs/dsd/handoffs/P18_CHECKPOINT.md \
  docs/dsd/P18_COMPATIBILITY_LEDGER.md docs/dsd/P18_RELEASE_NOTES.md \
  docs/dsd/RELEASE_NOTES_2.0.0.md \
  docs/dsd/RELEASE_NOTES_2.0.1.md \
  docs/dsd/RELEASE_NOTES_2.0.2.md \
  docs/dsd/P18_RELEASE_MANIFEST.json docs/dsd/P18_RELEASE_MANIFEST.schema.json \
  tests/dsd/reference/p18_fixture_matrix.json tests/dsd/seal_p18_manifest.py \
  tests/dsd/fixtures/p18/p18-22579200-dff-8-1-1.dff tests/dsd/fixtures/p18/p18-22579200-dff-8-1-17.dff tests/dsd/fixtures/p18/p18-22579200-dff-8-1-32769.dff \
  tests/dsd/fixtures/p18/p18-22579200-dff-8-2-1.dff tests/dsd/fixtures/p18/p18-22579200-dff-8-2-17.dff tests/dsd/fixtures/p18/p18-22579200-dff-8-2-32769.dff \
  tests/dsd/fixtures/p18/p18-22579200-dff-8-6-1.dff tests/dsd/fixtures/p18/p18-22579200-dff-8-6-17.dff tests/dsd/fixtures/p18/p18-22579200-dff-8-6-32769.dff \
  tests/dsd/fixtures/p18/p18-22579200-dsf-1-1-1.dsf tests/dsd/fixtures/p18/p18-22579200-dsf-1-1-17.dsf tests/dsd/fixtures/p18/p18-22579200-dsf-1-1-32769.dsf \
  tests/dsd/fixtures/p18/p18-22579200-dsf-1-2-1.dsf tests/dsd/fixtures/p18/p18-22579200-dsf-1-2-17.dsf tests/dsd/fixtures/p18/p18-22579200-dsf-1-2-32769.dsf \
  tests/dsd/fixtures/p18/p18-22579200-dsf-1-6-1.dsf tests/dsd/fixtures/p18/p18-22579200-dsf-1-6-17.dsf tests/dsd/fixtures/p18/p18-22579200-dsf-1-6-32769.dsf \
  tests/dsd/fixtures/p18/p18-45158400-dff-8-1-1.dff tests/dsd/fixtures/p18/p18-45158400-dff-8-1-17.dff tests/dsd/fixtures/p18/p18-45158400-dff-8-1-32769.dff \
  tests/dsd/fixtures/p18/p18-45158400-dff-8-2-1.dff tests/dsd/fixtures/p18/p18-45158400-dff-8-2-17.dff tests/dsd/fixtures/p18/p18-45158400-dff-8-2-32769.dff \
  tests/dsd/fixtures/p18/p18-45158400-dff-8-6-1.dff tests/dsd/fixtures/p18/p18-45158400-dff-8-6-17.dff tests/dsd/fixtures/p18/p18-45158400-dff-8-6-32769.dff \
  tests/dsd/fixtures/p18/p18-45158400-dsf-1-1-1.dsf tests/dsd/fixtures/p18/p18-45158400-dsf-1-1-17.dsf tests/dsd/fixtures/p18/p18-45158400-dsf-1-1-32769.dsf \
  tests/dsd/fixtures/p18/p18-45158400-dsf-1-2-1.dsf tests/dsd/fixtures/p18/p18-45158400-dsf-1-2-17.dsf tests/dsd/fixtures/p18/p18-45158400-dsf-1-2-32769.dsf \
  tests/dsd/fixtures/p18/p18-45158400-dsf-1-6-1.dsf tests/dsd/fixtures/p18/p18-45158400-dsf-1-6-17.dsf tests/dsd/fixtures/p18/p18-45158400-dsf-1-6-32769.dsf \
  tests/dsd/fixtures/p18/p18-dop-22579200-2-17.pcm24le tests/dsd/fixtures/p18/p18-dop-22579200-2-33.pcm24le tests/dsd/fixtures/p18/p18-dop-45158400-2-17.pcm24le \
  tests/dsd/fixtures/p18/p18-dop-45158400-2-33.pcm24le

# Scoped upstream-sync lifecycle regressions; no external network or fixtures.
.PHONY: check-sync-url check-sync-p10 check-sync
check-sync-url: all
	python3 $(srcdir)/tests/sync/test_url_process.py --sox $(abs_builddir)/src/sox$(EXEEXT)

check-sync-p10: all
	$(MAKE) -C test dsd_test_p10$(EXEEXT) dsd_test_io$(EXEEXT)
	python3 $(srcdir)/tests/sync/test_p10_path.py --source $(abs_srcdir) --build $(abs_builddir)

check-sync-p16-p18: all
	$(MAKE) -C test dsd_test_io$(EXEEXT) dsd_test_p16$(EXEEXT) dsd_test_p17$(EXEEXT) dsd_test_p18$(EXEEXT)
	python3 $(srcdir)/tests/sync/test_p16_p18_path.py --source $(abs_srcdir) --build $(abs_builddir)

check-sync-waveaudio:
	python3 $(srcdir)/tests/sync/test_waveaudio_teardown.py --source $(abs_srcdir)

check-sync: check-sync-url check-sync-p10 check-sync-p16-p18 check-sync-waveaudio

# Register-resident SDM qualification and independent original scalar oracle.
EXTRA_DIST += docs/dsd/SDM_REGISTER_PROOF.md \
  tests/dsd/SDM_REGISTER_QUALIFICATION.md \
  tests/dsd/test_sdm_register.c tests/dsd/run_sdm_register.py \
  tests/dsd/run_sdm_existing.py \
  tests/dsd/build_sdm_native.py tests/dsd/check_sdm_register_isa.py \
  tests/dsd/prepare_sdm_canonical.py \
  tests/dsd/bench_sdm_register.c tests/dsd/paired_sdm_bench.py \
  tests/dsd/paired_sdm_e2e.py \
  tests/dsd/reference/sdm_register_oracle/README.md \
  tests/dsd/reference/sdm_register_oracle/provenance.json \
  tests/dsd/reference/sdm_register_oracle/sdm.c \
  tests/dsd/reference/sdm_register_oracle/dsd_kernels_scalar.c \
  tests/dsd/reference/sdm_register_oracle/sdm_normal_commit_i.h \
  tests/dsd/reference/sdm_register_oracle/sdm_x86.h \
  tests/dsd/reference/sdm_register_oracle/sdm_p17_candidates.h \
  tests/dsd/reference/sdm_register_oracle/sdm_p19_candidates.h \
  tests/dsd/reference/sdm_register_oracle/sdm_p20_candidates.h

# 2.0.0 certified switched-resonator certificates and their exact checkers.
EXTRA_DIST += \
  tests/dsd/test_resonator.py \
  src/resonator/dsd64/proofs/certificate.json src/resonator/dsd64/proofs/check_certificate.py \
  src/resonator/dsd64/proofs/emit_header.py src/resonator/dsd64/results/proof.json \
  src/resonator/dsd128/proofs/certificate.json src/resonator/dsd128/proofs/check_certificate.py \
  src/resonator/dsd128/proofs/emit_header.py src/resonator/dsd128/results/proof.json

EXTRA_DIST += tests/pcm64/encode_probe.c tests/pcm64/encode.py \
  tests/pcm64/transcode_probe.c tests/pcm64/transcode.py \
  tests/pcm64/headroom_probe.c tests/pcm64/headroom.py \
  tests/pcm64/qualification.py \
  tests/pcm64/qualification/cancellation.py \
  tests/pcm64/qualification/verify.py \
  tests/pcm64/qualification/audited_workcopy.py \
  tests/pcm64/qualification/attestation.py \
  tests/pcm64/qualification/behavioral.py \
  tests/pcm64/qualification/reconstruction_reference.py \
  tests/pcm64/qualification/reference/accepted-reconstruction-sse2.zlib \
  tests/pcm64/qualification/reference/RECONSTRUCTION_REFERENCE.md \
  tests/pcm64/qualification/reference/accepted-physical-behavior.json \
  tests/pcm64/qualification/audited_spectrum.py \
  tests/pcm64/qualification/reference/accepted-8005f35.json \
  tests/pcm64/qualification/reference/stage-2.json \
  tests/pcm64/qualification/reference/stage-4.json \
  tests/pcm64/qualification/long_metrology.py \
  tests/pcm64/qualification/mutation_regression.py \
  tests/pcm64/qualification/reference/accepted-dsd64-constants.h \
  tests/pcm64/qualification/reference/accepted-dsd128-constants.h \
  tests/pcm64/qualification/AUDITED_WORKING_COPY.md \
  tests/pcm64/qualification/alignment.py \
  tests/pcm64/qualification/fir_probe.c \
  tests/pcm64/qualification/fir_reference.py \
  tests/pcm64/qualification/independent_fir.py tests/pcm64/qualification/reference_cascade.py tests/pcm64/qualification/cascade_probe.c \
  tests/pcm64/phase06a_report.py \
  tests/pcm64/decode/api_oracle.c tests/pcm64/decode.py \
  tests/pcm64/phase05b_corrective.py tests/pcm64/fifo_report_stop.c \
  tests/pcm64/bench_phase05b.py

EXTRA_DIST += tests/pcm64/output_formats.py tests/pcm64/routing.py \
  tests/pcm64/return_acceptance.py \
  tests/pcm64/fixtures/phase04/short-dsd64-stereo.dsf \
  tests/pcm64/fixtures/phase04/libsndfile-float32.rf64 \
  tests/pcm64/fixtures/phase04/libsndfile-float32.wav \
  tests/pcm64/fixtures/phase04/rf64-pcm-ds64-table-entry.wav \
  tests/pcm64/fixtures/phase04/riff-pcm-table-case-same-audio.wav \
  tests/pcm64/fixtures/phase04/rf64-pcm-nofact-ds64count0.wav \
  tests/pcm64/fixtures/phase04/rf64-pcm-nofact-ds64count8.wav \
  tests/pcm64/fixtures/phase04/riff-pcm-same-audio.wav

# Phase 01: stable, failure-sensitive private suite entry point. Selection of a
# later unimplemented suite must fail, not falsely pass by running zero cases.
PCM64_SUITE = foundation
PCM64_RESULTS = $(abs_top_builddir)/evidence/phase01
.PHONY: check-pcm64
check-pcm64: all
	$(MAKE) -C test pcm64_probe pcm64_coordinator_probe pcm64_wav_probe pcm64_flac_probe pcm64_decode_api_oracle pcm64_encode_probe pcm64_transcode_probe pcm64_headroom_probe dsd_test_p15_src_stage_export dsd_test_p07_reference pcm64_cascade_probe dsd_test_p10
	@if test '$(PCM64_SUITE)' = qualification -o '$(PCM64_SUITE)' = all; then \
	  $(MAKE) -C src sox_p08_qualification || exit $$?; fi
	python3 '$(abs_top_srcdir)/tests/pcm64/test_io_wav_harness.py'
	python3 '$(abs_top_srcdir)/tests/pcm64/test_binary_receipts.py'
	python3 '$(abs_top_srcdir)/tests/pcm64/run.py' --suite '$(PCM64_SUITE)' \
	  --sox '$(abs_top_builddir)/src/sox$(EXEEXT)' \
	  --qualification-sox '$(abs_top_builddir)/src/sox_p08_qualification$(EXEEXT)' \
	  --probe '$(abs_top_builddir)/test/pcm64_probe$(EXEEXT)' \
	  --decode-oracle '$(abs_top_builddir)/test/pcm64_decode_api_oracle$(EXEEXT)' \
	  --results '$(PCM64_RESULTS)'

# Small, dependency-free receipt self-test runs in ordinary make check too.
check-local:
	python3 '$(abs_top_srcdir)/tests/pcm64/test_binary_receipts.py'

# Frozen, independent receiver mutation fixtures (do not modify source DSP).
EXTRA_DIST += tests/pcm64/qualification/mutants/bandpower_no_onesided_x2.diff
EXTRA_DIST += tests/pcm64/qualification/mutants/bandpower_norm_sumw.diff
EXTRA_DIST += tests/pcm64/qualification/mutants/bandpower_unweighted_dc.diff
EXTRA_DIST += tests/pcm64/qualification/mutants/cascade_prec53.diff
EXTRA_DIST += tests/pcm64/qualification/mutants/cert_header_bit.diff
EXTRA_DIST += tests/pcm64/qualification/mutants/clamp_cli.diff
EXTRA_DIST += tests/pcm64/qualification/mutants/clamp_lib.diff
EXTRA_DIST += tests/pcm64/qualification/mutants/close_suppress_cli.diff
EXTRA_DIST += tests/pcm64/qualification/mutants/close_suppress_core.diff
EXTRA_DIST += tests/pcm64/qualification/mutants/decoder_core_halfgain.diff
EXTRA_DIST += tests/pcm64/qualification/mutants/dffpad_cli.diff
EXTRA_DIST += tests/pcm64/qualification/mutants/dupgain_core.diff
EXTRA_DIST += tests/pcm64/qualification/mutants/dupgain_file.diff
EXTRA_DIST += tests/pcm64/qualification/mutants/fenv_guard_off.diff
EXTRA_DIST += tests/pcm64/qualification/mutants/fir_coeff_center_2m20.diff
EXTRA_DIST += tests/pcm64/qualification/mutants/fir_coeff_center_ulp.diff
EXTRA_DIST += tests/pcm64/qualification/mutants/fir_ref_prec53.diff
EXTRA_DIST += tests/pcm64/qualification/mutants/fir_ref_window_shift.diff
EXTRA_DIST += tests/pcm64/qualification/mutants/int32_src_lib.diff
EXTRA_DIST += tests/pcm64/qualification/mutants/naive_round.diff
EXTRA_DIST += tests/pcm64/qualification/mutants/shift_native_core.diff

EXTRA_DIST += tests/pcm64/qualification/sox_fenv_wrapper.c
EXTRA_DIST += tests/pcm64/qualification/build_context.py

# AM1/P112: the four 1.1.2 FIR/clock qualifications adapted to the
# versioned encoder IDs and gain of this line. Keep the expensive numerical
# SRC qualification opt-in; avoid slowing the ordinary release CLI gate.
DSD112_RESULTS ?= $(abs_top_builddir)/.dsd-112-check-results
.PHONY: check-dsd-112
check-dsd-112: all
	$(MAKE) -C test dsd_test_p07_reference dsd_test_p10 dsd_test_p17 dsd_test_p15_src_stage_export dsd_test_fft_cache_init
	'$(abs_top_builddir)/test/dsd_test_fft_cache_init'
	OPENBLAS_NUM_THREADS=1 PYTHONDONTWRITEBYTECODE=1 python3 '$(abs_top_srcdir)/tests/dsd/checks/test_passband_112.py' --sox '$(abs_top_builddir)/src/sox$(EXEEXT)' --results '$(DSD112_RESULTS)/cli-passband.json'
	OPENBLAS_NUM_THREADS=1 PYTHONDONTWRITEBYTECODE=1 python3 '$(abs_top_srcdir)/tests/dsd/generators/generate_112_passbands.py' --check
	OPENBLAS_NUM_THREADS=1 PYTHONDONTWRITEBYTECODE=1 python3 '$(abs_top_srcdir)/tests/dsd/qualification/certify_112_passbands.py' --grid 8192 --output '$(DSD112_RESULTS)/filter-response.json'
	OPENBLAS_NUM_THREADS=1 PYTHONDONTWRITEBYTECODE=1 python3 '$(abs_top_srcdir)/tests/dsd/checks/test_full_path_112.py' --sox '$(abs_top_builddir)/src/sox$(EXEEXT)' --p07-unit '$(abs_top_builddir)/test/dsd_test_p07_reference' --p10-unit '$(abs_top_builddir)/test/dsd_test_p10' --p17-unit '$(abs_top_builddir)/test/dsd_test_p17' --stage-exporter '$(abs_top_builddir)/test/dsd_test_p15_src_stage_export' --results '$(DSD112_RESULTS)/full-path.json'

EXTRA_DIST += src/dsd_coeffs_112.h src/pcmdsd_coeffs_112.h \
  tests/dsd/checks/test_passband_112.py \
  tests/dsd/checks/test_full_path_112.py \
  tests/dsd/generators/generate_112_passbands.py \
  tests/dsd/qualification/certify_112_passbands.py \
  tests/dsd/support/current_mastering_112.py \
  tests/dsd/reference/mastering_passband_112.json

# Phase 08 finite validation is independent of the historical v2 accepted
# words. These tests fail on unexpected differences and report still-open
# mathematical/owner gates; they do not issue a release certificate.
PHASE08_RESULTS ?= $(abs_top_builddir)/.phase08-check-results
.PHONY: check-phase08
check-phase08: all
	$(MAKE) -C test pcm64_cascade_probe dsd_test_p15_src_stage_export dsd_test_p07_reference
	python3 '$(abs_top_srcdir)/tests/pcm64/qualification/immutable_reference_guard.py' --results '$(PHASE08_RESULTS)/reference-lock'
	python3 '$(abs_top_srcdir)/tests/pcm64/qualification/d6_route_bindings.py' --results '$(PHASE08_RESULTS)/d6-routes'
	python3 '$(abs_top_srcdir)/tests/pcm64/qualification/unified_reference.py' --sox '$(abs_top_builddir)/src/sox$(EXEEXT)' --results '$(PHASE08_RESULTS)/unified-decoder'
	python3 '$(abs_top_srcdir)/tests/pcm64/qualification/float_boundary.py' --sox '$(abs_top_builddir)/src/sox$(EXEEXT)' --results '$(PHASE08_RESULTS)/float-boundary'
	OPENBLAS_NUM_THREADS=1 python3 '$(abs_top_srcdir)/tests/pcm64/qualification/reference_cascade.py' --source '$(abs_top_srcdir)' --exporter '$(abs_top_builddir)/test/dsd_test_p15_src_stage_export' --src-probe '$(abs_top_builddir)/test/dsd_test_p07_reference' --cascade-probe '$(abs_top_builddir)/test/pcm64_cascade_probe' --results '$(PHASE08_RESULTS)/p2-encoder-frontend'
	OPENBLAS_NUM_THREADS=1 python3 '$(abs_top_srcdir)/tests/pcm64/qualification/final_src_reference.py' --sox '$(abs_top_builddir)/src/sox$(EXEEXT)' --exporter '$(abs_top_builddir)/test/dsd_test_p15_src_stage_export' --results '$(PHASE08_RESULTS)/p3-final-src'
	OPENBLAS_NUM_THREADS=1 python3 '$(abs_top_srcdir)/tests/pcm64/qualification/gain_libm_reference.py' --results '$(PHASE08_RESULTS)/d6-libm'
	python3 '$(abs_top_srcdir)/tests/pcm64/qualification/coremath_gain_reference.py' --source '$(abs_top_srcdir)' --build '$(abs_top_builddir)' --sox '$(abs_top_builddir)/src/sox$(EXEEXT)' --cc '$(CC)' --results '$(PHASE08_RESULTS)/d6-coremath'
	python3 '$(abs_top_srcdir)/tests/pcm64/qualification/gain_dither_policy.py' --sox '$(abs_top_builddir)/src/sox$(EXEEXT)' --results '$(PHASE08_RESULTS)/am4-gain-dither'
	python3 '$(abs_top_srcdir)/tests/pcm64/qualification/d11_bound_accounting.py' --self-test --results '$(PHASE08_RESULTS)'
	OPENBLAS_NUM_THREADS=1 python3 '$(abs_top_srcdir)/tests/pcm64/qualification/d11_bound_accounting.py' --sox '$(abs_top_builddir)/src/sox$(EXEEXT)' --results '$(PHASE08_RESULTS)'
	python3 '$(abs_top_srcdir)/tests/pcm64/qualification/metrology_parity.py' --results '$(PHASE08_RESULTS)/audited-metrology'
	python3 '$(abs_top_srcdir)/tests/dsd/reference/analysis-v1/verify.py' --results '$(PHASE08_RESULTS)/frozen-analysis-v1'
	python3 '$(abs_top_srcdir)/tests/pcm64/qualification/v3_analysis_v1.py' --sox '$(abs_top_builddir)/src/sox$(EXEEXT)' --results '$(PHASE08_RESULTS)/v3-analysis-v1'
	python3 '$(abs_top_srcdir)/tests/pcm64/qualification/phase08_gates.py' --sox '$(abs_top_builddir)/src/sox$(EXEEXT)' --results '$(PHASE08_RESULTS)'

# Keep the Phase 08 owner override, scoped independent witnesses and exact
# audited analysis source available in source distributions. The full historic
# v2 accepted-reference corpus remains in its original, unchanged location.
EXTRA_DIST += docs/dsd/PHASE08_IMPLEMENTATION_STATUS_2026-11-21.md \
  docs/dsd/PHASE08_ARITHMETIC_BOUND_PROPOSAL_2026-11-21.md \
  docs/dsd/PHASE08_D11_OWNER_REVIEW_2026-11-21.md \
  docs/dsd/amendments/PHASE08_OWNER_DECISIONS_2026-11-20.md \
  docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_1_2026-11-22.md \
  docs/dsd/amendments/basis/CORE_MATH_D6_gain_dither_verdict_2026-11-22.md \
  docs/dsd/amendments/PHASE08_CORRECTED_SPEC_2026-11-20.md \
  tests/pcm64/qualification/unified_reference.py \
  tests/pcm64/qualification/float_boundary.py \
  tests/pcm64/qualification/decoder_boundary_inject.c \
  tests/pcm64/qualification/final_src_pair_trace.c \
  tests/pcm64/qualification/final_src_reference.py \
  tests/pcm64/qualification/gain_libm_reference.py \
  tests/pcm64/qualification/coremath_gain_probe.c \
  tests/pcm64/qualification/coremath_gain_reference.py \
  tests/pcm64/qualification/d6_route_bindings.py \
  tests/pcm64/qualification/gain_dither_policy.py \
  tests/pcm64/qualification/d11_bound_accounting.py \
  tests/pcm64/qualification/immutable_reference_guard.py \
  tests/pcm64/qualification/metrology_parity.py \
  tests/pcm64/qualification/v3_analysis_v1.py \
  tests/pcm64/qualification/phase08_gates.py \
  tests/pcm64/qualification/vendor_audited_v2/dsdqual/__init__.py \
  tests/pcm64/qualification/vendor_audited_v2/dsdqual/analysis.py \
  tests/pcm64/qualification/vendor_audited_v2/dsdqual/common.py \
  tests/pcm64/qualification/vendor_audited_v2/dsdqual/dsf.py

# Quick production checks, independent of the separately preserved oracle.
.PHONY: check-dsd-sdm12 check-dsd-sdm12-reference
check-dsd-sdm12: all
	$(MAKE) -C test dsd_test_sdm12_native$(EXEEXT) dsd_test_sdm12_start_failure$(EXEEXT)
	"$(abs_builddir)/test/dsd_test_sdm12_start_failure$(EXEEXT)"
	"$(abs_builddir)/test/dsd_test_sdm12_native$(EXEEXT)" --negative
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_sdm12_cli.py" --sox "$(abs_builddir)/src/sox"
	if test -n "$(OPENMP_CFLAGS)"; then omp=yes; else omp=no; fi; \
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_sdm12_correction.py" --sox "$(abs_builddir)/src/sox" --openmp $$omp
if NATIVE_F64
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_sdm12_binary64.py" --sox "$(abs_builddir)/src/sox"
else
	@echo "SKIP SDM-12 native binary64 checks: configured --disable-native-f64"
endif

# Explicit qualification against the unchanged audit-corrected archive.
# Requires NumPy 2.3.5; the oracle and historical evidence are not build inputs.
SDM12_R16_ROOT ?=
SDM12_RESULTS ?= $(abs_builddir)/.dsd-check-results/sdm12
check-dsd-sdm12-reference: check-dsd-sdm12
	@test -f "$(SDM12_R16_ROOT)/correction_2026-11-30/HANDOFF.md" || { echo 'Set SDM12_R16_ROOT to the extracted audit-corrected SDM12_R8 tree' >&2; exit 2; }
	cd "$(SDM12_R16_ROOT)" && sha256sum -c SHA256SUMS_R16_CORRECTION
	python3 -c 'import numpy; assert numpy.__version__ == "2.3.5", "R16 requires NumPy 2.3.5"'
	mkdir -p "$(SDM12_RESULTS)"
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_sdm12_reference.py" --r16-root "$(SDM12_R16_ROOT)" --unit "$(abs_builddir)/test/dsd_test_sdm12_native$(EXEEXT)" --out "$(SDM12_RESULTS)/native.json"
	cd "$(SDM12_R16_ROOT)" && python3 correction_2026-11-30/tests/test_native.py
	cd "$(SDM12_R16_ROOT)" && python3 correction_2026-11-30/tests/test_machine.py
	cd "$(SDM12_R16_ROOT)" && python3 correction_2026-11-30/tests/test_coverage.py

EXTRA_DIST += tests/dsd/test_sdm12_cli.py tests/dsd/test_sdm12_correction.py tests/dsd/test_sdm12_reference.py \
  tests/dsd/test_sdm12_replay.py tests/dsd/measure_sdm12_bands.py \
  tests/dsd/benchmark_sdm12_integration.py tests/dsd/benchmark_sdm12_native_adapter.py \
  tests/dsd/benchmark_sdm12_worker_cost.py \
  docs/dsd/SDM12_R16_INTEGRATION.md docs/dsd/amendments/SDM12_PROFILE_ACCEPTANCE_2026-11-30.md

EXTRA_DIST += tests/dsd/test_sdm12_binary64.py \
  docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_2_2026-11-22.md \
  docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_3_2026-12-01.md \
  docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_4_2026-12-01.md \
  tests/dsd/test_fft_cache_init.c

.PHONY: check-dsd-sdm10
check-dsd-sdm10: all
	$(MAKE) -C test dsd_test_sdm10_native$(EXEEXT)
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_sdm10_cli.py" --sox "$(abs_builddir)/src/sox$(EXEEXT)"

EXTRA_DIST += tests/dsd/test_sdm10_cli.py docs/dsd/SDM10_R9_INTEGRATION.md \
  docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_5_2026-12-01.md

.PHONY: check-dsd-sdm7 check-dsd-sdm7-reference
check-dsd-sdm7: all
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_sdm7_receipts.py"
	$(MAKE) -C test dsd_test_sdm7_native$(EXEEXT)
	SOX_DSD_SDM7_BACKEND=portable "$(abs_builddir)/test/dsd_test_sdm7_native$(EXEEXT)" --self-test
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_sdm7_integration.py" --sox "$(abs_builddir)/src/sox$(EXEEXT)" --unit "$(abs_builddir)/test/dsd_test_sdm7_native$(EXEEXT)"

SDM7_R13_ROOT ?=
SDM7_RESULTS ?= $(abs_builddir)/.dsd-check-results/sdm7
check-dsd-sdm7-reference: check-dsd-sdm7
	@test -f "$(SDM7_R13_ROOT)/tools/qualify_r4.py" || { echo 'Set SDM7_R13_ROOT to the extracted innermost sdm7-r7 directory' >&2; exit 2; }
	mkdir -p "$(SDM7_RESULTS)"
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/verify_sdm7_avx_lyap.py" --source "$(abs_srcdir)" --r13 "$(SDM7_R13_ROOT)" --out "$(SDM7_RESULTS)/avx-certificate.json"
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/verify_sdm7_avx_lyap.py" --source "$(abs_srcdir)" --r13 "$(SDM7_R13_ROOT)" --tier avx2 --out "$(SDM7_RESULTS)/avx2-certificate.json"
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_sdm7_reference.py" --r13 "$(SDM7_R13_ROOT)" --unit "$(abs_builddir)/test/dsd_test_sdm7_native$(EXEEXT)" --out "$(SDM7_RESULTS)/native.json"
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_sdm7_partial_reference.py" --r13 "$(SDM7_R13_ROOT)" --unit "$(abs_builddir)/test/dsd_test_sdm7_native$(EXEEXT)" --out "$(SDM7_RESULTS)/partial.json"

EXTRA_DIST += tests/dsd/test_sdm7_integration.py tests/dsd/test_sdm7_reference.py tests/dsd/test_sdm7_partial_reference.py tests/dsd/test_sdm7_receipts.py tests/dsd/verify_sdm7_avx_lyap.py \
  docs/dsd/SDM7_R13_INTEGRATION.md docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_6_2026-12-02.md

.PHONY: check-dsd-sdm256
check-dsd-sdm256: all
	$(MAKE) -C test dsd_test_sdm256_native$(EXEEXT)
	SOX_DSD_SDM256_BACKEND=portable "$(abs_builddir)/test/dsd_test_sdm256_native$(EXEEXT)" --self-test
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_sdm256_cli.py" --sox "$(abs_builddir)/src/sox$(EXEEXT)" --unit "$(abs_builddir)/test/dsd_test_sdm256_native$(EXEEXT)"

EXTRA_DIST += tests/dsd/test_sdm256_cli.py docs/dsd/SDM256_R5_INTEGRATION.md \
  docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_7_2026-12-03.md

.PHONY: check-dsd-sdm1024
check-dsd-sdm1024: all
	$(MAKE) -C test dsd_test_sdm1024_native$(EXEEXT)
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_sdm1024_cli.py" --sox "$(abs_builddir)/src/sox$(EXEEXT)" --unit "$(abs_builddir)/test/dsd_test_sdm1024_native$(EXEEXT)"

EXTRA_DIST += tests/dsd/test_sdm1024_cli.py docs/dsd/SDM1024_INTEGRATION.md
EXTRA_DIST += tests/dsd/qualify_sdm1024.py

# W2: historical shared PCM effects, actual configured ELF and loader modes.
PCM3_FIXTURE =
PCM3_JSON =
.PHONY: check-dsd-pcm3
check-dsd-pcm3: all
	test -n "$(PCM3_FIXTURE)"
	@if test -x "$(abs_builddir)/src/.libs/sox"; then \
	  python3 "$(srcdir)/tests/dsd/pcm3.py" --fixture "$(PCM3_FIXTURE)" \
	    --candidate "$(abs_builddir)/src/.libs/sox" --candidate-libdir "$(abs_builddir)/src/.libs" $(if $(PCM3_JSON),--json "$(PCM3_JSON)"); \
	else \
	  python3 "$(srcdir)/tests/dsd/pcm3.py" --fixture "$(PCM3_FIXTURE)" \
	    --candidate "$(abs_builddir)/src/sox" $(if $(PCM3_JSON),--json "$(PCM3_JSON)"); \
	fi
EXTRA_DIST += tests/dsd/pcm3.py tests/dsd/pcm3-cases.jsonl
EXTRA_DIST += tests/dsd/pcm-parent.py

.PHONY: check-dsd-sdm512
check-dsd-sdm512: all
	$(MAKE) -C test dsd_test_sdm512_native$(EXEEXT) dsd_test_enc_01$(EXEEXT)
	"$(abs_builddir)/test/dsd_test_enc_01$(EXEEXT)"
	SOX_DSD_SDM512_BACKEND=portable "$(abs_builddir)/test/dsd_test_sdm512_native$(EXEEXT)" --self-test
	PYTHONDONTWRITEBYTECODE=1 python3 "$(abs_srcdir)/tests/dsd/test_sdm512_cli.py" --sox "$(abs_builddir)/src/sox$(EXEEXT)" --unit "$(abs_builddir)/test/dsd_test_sdm512_native$(EXEEXT)"

EXTRA_DIST += tests/dsd/test_sdm512_cli.py docs/dsd/SDM512_R15_INTEGRATION.md \
  docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_8_2026-12-03.md

# SoX DSD 2.0.0: owner amendments 9-12 (read by the immutable guard) and the
# documents that RELEASE_NOTES_2.0.0.md links to.
EXTRA_DIST += docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_9_2026-12-28.md \
  docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_10_2026-12-28.md \
  docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_11_2026-12-29.md \
  docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_12_2026-12-29.md \
  docs/dsd/amendments/P21_HIGH_RATE_ENABLEMENT_2026-10-23.md \
  docs/dsd/OUTSTANDING_ISSUES.md docs/dsd/ZERO_SPILL.md \
  docs/dsd/PHASE01_OWNER_LEVEL_POLICY_2026-11-09.md

# SoX DSD 2.0.1: owner amendment 13 (read by the immutable guard) and its
# pinned-source ledger.
EXTRA_DIST += docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_13_2026-12-30.md \
  docs/dsd/amendments/ledger-2.0.1.tsv

# SoX DSD 2.0.2: owner amendment 14 (read by the immutable guard) and its
# pinned-source ledger.
EXTRA_DIST += docs/dsd/amendments/PHASE08_OWNER_AMENDMENT_14_2026-12-31.md \
  docs/dsd/amendments/ledger-2.0.2.tsv

# Owner-supplied immutable P07 raw controls for the public rate comparator.
EXTRA_DIST += tests/dsd/results/P07/numeric/public-rate-goldens.json \
  tests/dsd/results/P07/numeric/control-raw/352to705.s32le.raw \
  tests/dsd/results/P07/numeric/control-raw/352to96.s32le.raw \
  tests/dsd/results/P07/numeric/control-raw/705to384.s32le.raw \
  tests/dsd/results/P07/numeric/control-raw/705to48.s32le.raw \
  tests/dsd/results/P07/numeric/control-raw/705to48_high.s32le.raw \
  tests/dsd/results/P07/numeric/control-raw/88to192.s32le.raw \
  tests/dsd/results/P07/numeric/control-raw/88to44.s32le.raw \
  tests/dsd/results/P07/numeric/control-raw/88to48.s32le.raw \
  tests/dsd/results/P07/numeric/control-raw/88to48_high.s32le.raw \
  tests/dsd/results/P07/numeric/control-raw-long/705to48_high_long.s32le.raw \
  tests/dsd/results/P07/numeric/control-raw-long/705to48_high_long.json
