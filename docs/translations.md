# Translated UI strings (assets/lang)

**When implementing new UI, translations come last, in their own commit after everything else is
done.** Write the English strings, get the feature built and working, commit that - then stop and ask
the user to check the English wording before translating anything. The English string is what all ~47
languages get derived from, so rewording it afterwards means redoing the whole sweep.

One .ini file per language, keyed by section and key against `assets/lang/en_US.ini`. **Don't hand-edit
the ~47 files**, and don't run the AI commands in `Tools/langtool` either - you can read the call site,
which its fixed prompt can't. Do the translating yourself and let the tool do the file surgery. Run it
from `Tools/langtool`:

1. Work out what the string actually means before translating it: find where it's used in the C++,
   what any `%1`/`%d` placeholders get substituted with, how long it can be without breaking the
   layout, and how neighboring keys are already phrased in each language (that's your style guide).
2. Write a scratch file, one line per language, named after the ini file minus the extension, with
   the English string under `en_US`:
   ```ini
   [Single]
   en_US = Test string
   sv_SE = Teststräng
   lt-LT = Testeilutė
   ```
   For a key that already exists, the `en_US` line has to be the current English text character for
   character - it overwrites `en_US.ini` like any other language, so a stray reword there quietly
   changes the string all the others were just translated from. Diff `en_US.ini` afterwards to check
   it didn't move.
   No trailing `# comments` on those lines, they'd end up inside the translation. Placeholders have to
   survive verbatim. If you don't know a language well enough, leave it out - step 4 gives it the
   English string as a placeholder, which is much better than a confident guess. If a language
   deliberately keeps the English string (a term like "Vsync" that isn't
   translated), do include it with the English text - it gets written with a `# same as English`
   comment, which stops langtool from trying to translate it again on every later run.
3. `cargo run -- import-single <scratch-file> <Section> "<Key>"` writes them all in, including a new
   key in en_US.ini, tagged `# AI translated` except for the en_US line, which is the string the rest
   were translated from. Note it overwrites existing values for that key, so take care with keys that
   already have human translations, and that the section has to exist already - langtool won't create
   one.
4. `cargo run -- add-new-key <Section> "<Key>"` gives every language you skipped the English string
   as a placeholder - the key's value in en_US.ini, usually the key itself, with no
   `# same as English` marker, so it still reads as outstanding work - and leaves the translated
   ones untouched. Always do this: every language file
   should end up with the key. A missing key falls back to English at runtime anyway, but in the
   files it's indistinguishable from a translated one, so translators can't see what's left.
   `copy-missing-lines` does the same job across every key in the repo at once, which is a different
   job - it'll bury a two-string change under several hundred lines of unrelated housekeeping.
5. `cargo run -- validate` at the end, always. It checks that placeholders survived and exits
   non-zero if anything is off.

## Writing a good translation

Advice from a zh_CN translator who reviewed a batch of our AI translations (PR #23162; the verdict was
that the work was decent but skipped the context):

- **Respect the target language's own expression and grammar.** Write what a native UI would say,
  not the English word order in other words. "Play game launch animation like the PSP" became
  "播放 PSP 风格的游戏启动动画" (play a PSP-style launch animation), not "像PSP一样播放…".
- **Interpret where a literal rendering wouldn't be understood.** Translate what the setting does,
  which the call site tells you - the English key can be narrower or broader than its words:
  - "Playing on TV" is drawn whenever the game is on another output, so it became "external screen".
  - "Prevent loading overlays" (now "Prevent loading external Vulkan layers") is
    `bVulkanDisableImplicitLayers` - Steam/OBS-style screen overlays. The old "防止加载重叠" (prevent
    loading overlap) was meaningless.
  - "Load overlay image..." loads a bezel/border image, and says so in the new translation.
  - "Rotate controls" rotates the direction the controls act in, not "the controls".
- **Balance accuracy and comprehension.** Hints can be rephrased for the reader ("Keep this enabled
  if you don't know what that means" → "if unsure what it does, keep it enabled"), and a checkbox
  label can drop "instead of TCP" when unchecked already means TCP. Facts can't move: numbers, ranges,
  defaults and which option is which stay exactly as in English.
- **Use the current word for recent computer terms**, the one that language's users and its own
  OS/app UIs use now, not a literal coinage: "deep link" is 直达链接 in zh_CN, a window "not focused"
  is 失去焦点, and the file already calls the gesture bar 小白条.
- **Be consistent within the file.** Use the term the file has settled on (zh_CN says 即时存档 for
  savestate, so not 保存状态). A key that appears in more than one section gets the same translation
  in each - "Rewind Snapshot Interval" had two different ones.
- **Names are names.** Theme names describe the look: read `assets/themes/<name>.ini` and name the
  colors (Strawberry → 草莓红, Vinewood → 橄榄藤绿) rather than translating the noun.
- **Write for the widget.** A string shown as the body of a Delete/Cancel popup can end with the
  question the language would naturally ask ("确定要继续？"), even where English just states the
  consequence.

This applies to every key in a batch. When filling in many strings at once, the temptation is to
skip the call-site lookup for the "obvious" ones; those were most of what the PR had to fix.

The other mechanical jobs (renaming and moving keys, sorting sections) are langtool commands too -
prefer them over editing the ini files by hand.

To find strings the code looks up but en_US.ini doesn't have, run `cargo run -- find-missing-keys`.
Before adding one, check whether the key is already in a different section - that usually means the
code asks the wrong category, and the fix is in the code.

