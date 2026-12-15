# Thai word list

`thaidict.txt` is ICU's Thai break-iterator dictionary, taken unchanged from
`icu4c/source/data/brkitr/dictionaries/thaidict.txt` at the ICU tag
`release-79.1` (https://github.com/unicode-org/icu). It is distributed under
the Unicode License v3; see `LICENSE-ICU`.

`tools/build_dict.py` compiles it into the binary trie that `ThaiDictionary`
reads.
