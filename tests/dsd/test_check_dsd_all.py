#!/usr/bin/env python3
"""Run the actual check-dsd recipe with fake commands, without DSP work."""
import pathlib, re, subprocess, tempfile, os, sys
source = pathlib.Path(__file__).resolve().parents[2]
makefile = (source / "Makefile.am").read_text()
# Include the real aggregate recipe, its helper variable(s), and nothing else.
start = makefile.index("check-dsd: all\n")
end = re.search(r"(?m)^[^\t#\s].*$", makefile[start+len("check-dsd: all\n"):])
recipe = makefile[start:start+len("check-dsd: all\n")+end.start()]
variables = "\n".join(line for line in makefile.splitlines() if line.startswith("DSD_STEP"))
with tempfile.TemporaryDirectory() as d:
    d = pathlib.Path(d)
    fake = d / "fake"
    fake.write_text("""#!/bin/sh
case "$1" in
  --tiers) echo scalar; exit 0;;
  *run.py) echo 'FAIL forced-run-case'; exit 7;;
  *test_seek.py) echo 'FAIL forced-seek-case'; exit 8;;
  *test_p17_numeric.py) echo 'PASS final-step'; exit 0;;
esac
exit 0
""")
    fake.chmod(0o755)
    (d/"test").mkdir()
    for target in set(re.findall(r"\$\(abs_builddir\)/test/([a-zA-Z0-9_]+)",recipe)):
        (d/"test"/target).symlink_to(fake)
    (d/"src").mkdir()
    (d/"src"/"soxconfig.h").write_text("")
    (d/"bin").mkdir()
    # Use the real interpreter for the aggregate step helper, fake test programs.
    (d/"bin"/"python3").write_text(f"""#!/bin/sh
case "$1" in
  *check_dsd_step.py) exec "{sys.executable}" "$@";;
esac
exec "{fake}" "$@"
""")
    (d/"bin"/"python3").chmod(0o755)
    (d/"Makefile").write_text(f"""DSD_PHASE = P18
DSD_RESULTS = {d}/results
srcdir = {source}
abs_builddir = {d}
MAKE = {fake}
{variables}
all:
\t@:
{recipe}
""")
    p=subprocess.run(["make","-f",str(d/"Makefile"),"check-dsd"],cwd=d,
        env={**os.environ,"PATH":str(d/"bin")+":"+os.environ["PATH"]},text=True,
        stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
    print(p.stdout)
    assert p.returncode != 0
    assert "PASS final-step" in p.stdout, "later recipe was not run"
    summary = p.stdout.split("check-dsd summary")[-1]
    assert "forced-run-case" in summary and "forced-seek-case" in summary, "failed cases missing from summary"
