# YAGF and ABBYY FineReader

What a FineReader user looks for in YAGF: what YAGF does the same way, what
was added to close the gap, and what is still missing. FineReader's side
follows its user guide for versions 12–16 (the OCR Editor, Verify Text and
export settings); details vary between FineReader editions.

## Checking the recognized text

| FineReader | YAGF |
|---|---|
| Characters recognized with low confidence are highlighted in the Text pane. | Words recognized with confidence under 70% have an amber background in the text editor, and amber boxes on the page; hovering shows the confidence. **Uncertain words** (format toolbar, **Tools → Review**) turns the marking off. With Cuneiform (cuneiform-ai with `--char-confs`) only the uncertain *letters* of such a word are marked, and the tooltip gives the letter's confidence and the word's; other engines report confidence per word, so their words are marked whole. *(added)* |
| Words not in the dictionary are underlined. | **Spell check** underlines them in red, in every language of the block (`ukr+eng`): each word is checked only by the dictionaries of its own script, so the Ukrainian dictionary does not pass English typos and the English one does not flag Ukrainian words. |
| Spelling uses its own dictionaries. | Hunspell is used directly, with the dictionaries of LibreOffice, Firefox and the system (`/usr/share/hunspell`, LibreOffice's `dict-*` extensions, `DICPATH`, a `dictionaries` folder next to the program). Enchant 2 is still used for languages only it has. Both are optional and loaded at run time. *(added: Hunspell)* |
| **Add to dictionary**, **Ignore all** in Verify Text. | The same two commands in the right-click menu of an underlined word. The personal dictionary is a plain list (`~/.local/share/yagf2/dictionary.txt`, or `YAGF_PERSONAL_DICTIONARY`), shared by the editor, the navigator and the formula retries. *(added)* |
| **Verify Text** walks through uncertain words with the image fragment. | **Document navigator** (`Ctrl+Shift+J`) lists uncertain words, spelling flags, conflicting readings and suspect geometry over the whole document; `F4` / `Shift+F4` go to the next or previous one. **Review word…** shows the crop and can ask a vision model for readings. |
| **Find**, **Replace** over the document. | **Edit → Find…** (`Ctrl+F`) and **Find and replace…** (`Ctrl+H`) search every recognized page, in reading order, with **Match case** and **Whole words**; a phrase can run over several words. **Replace all** is one step to undo. Tables and display formulas are not searched. *(added)* |
| Corrected text is linked to the image. | Selecting words or blocks on the scan shows them in the editor and back; corrections keep their source boxes and survive re-recognition. |

## Recognition and layout

| FineReader | YAGF |
|---|---|
| Its own engine, about 200 languages, automatic language detection. | Tesseract, Cuneiform (with `auto` and combined languages such as `ukr+eng`), neural services (PaddleOCR-VL, Surya, docTR, vision models); several engines on one page. |
| Area types: text, picture, table, background picture, barcode. | Blocks: text, table (read by Cuneiform as a grid), **barcode**, math, mixed, picture, not text. AI page areas (PP-DocLayoutV3). A barcode block is read with ZBar (`libzbar0`, loaded at run time): EAN/UPC, ISBN, Code 39/93/128, Interleaved 2 of 5, Codabar, DataBar and QR codes, a code a line, exported as text. *(added: barcode)* |
| Image preprocessing, photo correction (perspective, curved lines). | **Improve page…**, **Restore damaged page…**, and photo clean-up (page squared, light levelled, lines straightened) — the same processing as `cuneiform --photo`. |
| User patterns for unusual fonts. | Symbol recognition rules and native OCR adaptation from reviewed examples. |
| Formulas: recognized as pictures. | Formulas recognized as LaTeX, edited with a live preview, exported as Word equations, MathML or typeset PDF. |

## Saving the result

| FineReader | YAGF |
|---|---|
| DOCX, ODT, RTF, EPUB, FB2, HTML, TXT, XLSX, CSV, PPTX. | DOCX, **ODT, RTF, EPUB** *(added: through the same Pandoc export as Word; equations are Word equations in DOCX and ODT, MathML in EPUB, TeX text in RTF)*, layout HTML, scientific-book HTML, plain text, LaTeX, structured JSON, **FB2** *(added: a section a page, headings as subtitles, tables and pictures inside; valid against the FictionBook 2.0 schema)*, **tables as XLSX or CSV** *(added: a sheet per table with merged cells, header rows in bold and numbers as numbers; CSV in UTF-8 for Excel)*. *PPTX is missing.* |
| Searchable PDF, PDF/A. | Searchable PDF, formatted PDF (corrected text in the page's blocks), PDF/A (OCRmyPDF). |
| Batch conversion, Hot Folder. | **Recognize all pages**, the `cuneiform` and `yagf2-benchmark` command lines, **Tools → Watched folder…** *(added)*: files put in a folder are recognized with the current recognition settings and exported to another folder in any of the formats above, then moved to `processed` (or `failed`); it goes on while you work, and again after a restart. |
| PDF editor (annotations, forms, signatures), document comparison. | Out of scope. |

## Still to do

- PowerPoint (PPTX) export.
- A schedule for the watched folder (it now runs whenever YAGF is open).
