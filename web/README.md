# Results console (web)

`console.html` is the page published as the TickScope results artifact. It fetches `book.json`, a 2-minute L3 book excerpt made by `engine/src/book_export.cpp`:

```
zstd -dc data.nosync/raw/20250319/ch310_*.slim.zst | build/book_export --front 4916 \
  --from $(date -u -d '2025-03-19 17:59:00' +%s) --to $(date -u -d '2025-03-19 18:01:00' +%s) > web/book.json
```

`book.json` is derived from CME data and is not committed (course use only).
