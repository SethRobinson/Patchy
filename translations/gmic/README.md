# G'MIC filter text translations

`gmic_<code>.ts` translate the interface text of the G'MIC standard filter library
(`src/filters/gmic/gmic_stdlib.gmic`, G'MIC 4.0.5, https://gmic.eu, Copyright David
Tschumperlé and the G'MIC contributors, GREYC / CNRS): filter and folder names, parameter
labels, choice entries and notes. They are a translation of that CeCILL-C text and are
released under the CeCILL-C license, the license under which Patchy uses G'MIC; its text
is `src/filters/gmic/COPYING`. Patchy's own code stays under the MIT License.

None of this text comes from G'MIC-Qt or its translation files.

`gmic_contexts.txt` lists the strings that need a different translation in one filter
(`<filter id><TAB><English text>`).

The catalogs are generated and checked by `scripts/dev/gmic/gmic_translations.py`;
translators edit only the `<translation>` text. See `docs/gmic-translations.md`.
