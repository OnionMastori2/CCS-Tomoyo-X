# Translation

- `glossary.tsv`: fixed terms, including the Dreamcast → Xbox hardware wording (README §7.1).
- The Japanese script is **not** committed. Generate it locally from your own disc:

  ```
  python tools/extract_disc.py <track03.bin> <extracted>
  python tools/dump_strings.py <extracted>/1ST_READ.BIN <work>/strings_ja.tsv
  ```

  That gives 823 strings (about 12,300 characters) with guest addresses.
  Inline control codes such as `@A`, `@1`, `@5` must be kept as they are.
- English lines are committed here as `strings_en.tsv` (address → English), so the
  repo carries only translation-authored text.
