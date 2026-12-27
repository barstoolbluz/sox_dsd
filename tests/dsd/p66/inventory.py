#!/usr/bin/env python3
"""Source-site census. Conservative lexical candidates, not reachability proof."""
import csv, pathlib, re, sys
root=pathlib.Path(sys.argv[1])
patterns={
 "allocation":r"\b(?:malloc|calloc|realloc|reallocarray|strdup|strndup|aligned_alloc|posix_memalign|memalign|valloc|mmap|alloca|lsx_[a-z_]*(?:alloc|strdup|memdup)|sox_create_effect(?:s_chain)?|sox_open_mem(?:_read|_write)?|open_memstream|fmemopen|pthread_create|omp_init_lock|[A-Za-z0-9_]*(?:_new|_create|_init_alloc))\s*\(",
 "growth":r"\b(?:fwrite|fputc|putc|fputs|fprintf|ftruncate|truncate|write|pwrite|writev|pwritev|posix_fallocate|fallocate|lsx_write[a-z_0-9]*|lsx_tmpfile|tmpfile|mkstemp|fopen|fdopen|lsx_fopen|open|creat|[A-Za-z0-9_]*(?:_write|_write_samples|_encode|_encode_frame))\s*\(",
}
# Raw call candidates are deliberately not inferred to be charged from filename.
explicit=re.compile(r"\b(?:lsx_dsd_(?:malloc|calloc|realloc|memory_claim|spool_reserve|effect_spool_reserve|output_reserve)|format_claim(?:_metadata|_stream)?|dsd_disk_reserve)\s*\(")
w=csv.writer(sys.stdout,delimiter="\t",lineterminator="\n")
w.writerow(["path","line","kind","site-status","source"])
for p in sorted((root/"src").rglob("*")):
    if p.suffix not in (".c",".h",".inc",".cpp",".cc"):continue
    if not p.is_file():continue
    for i,line in enumerate(p.read_text(errors="replace").splitlines(),1):
        for kind,pat in patterns.items():
            if re.search(pat,line):
                # A lexical direct call is not a proof of its enclosing route.
                status="explicit-request-or-reservation-site" if explicit.search(line) else "requires-route-adjudication"
                w.writerow([p.relative_to(root),i,kind,status,line.strip()])
