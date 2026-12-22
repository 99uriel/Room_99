# Room 99 — Asistente de mezcla y máster (v1)

Works offline from rules, with no cloud and no API keys. It has two separate halves, so an LLM could later replace the second one:

1. **Analysis** (`room99::assistant::Assistant::analyse`, C++): it renders each **audible** track solo through its pedals and fader with `te::EditRenderer` (32-bit float WAV, the whole song plus a 0.5 s tail, on the render thread). **Muted** tracks are read straight from their clips' files, with the fader applied and no pedals. Every track is analysed in 100 ms frames: K-weighted loudness (BS.1770), energy, peak, and 5 bands from an FFT (graves <150 Hz, cuerpo 150–500 Hz, medios 500 Hz–2 kHz, presencia 2–5 kHz, aire >8 kHz). The rendered tracks are then summed into the pre-master mix, and `exporter::measure()` gives its LUFS and true peak. If the master has plugins or a volume change, it also renders the song "as the export would sound". This all runs on the render thread plus one background thread, so it never blocks the message thread or the audio thread. Playback stops while it runs, as it does for an export.
2. **Suggestions** (`room99::assistant::suggest(analysis)`, a pure function): analysis JSON in, report JSON out.

`apply(payload)` performs one suggestion with existing engine operations: `Session::setTrack` (volume/pan), `pedals::add` plus built-in EQ/compressor values, and an EQ → compressor → limiter chain on `edit.getMasterPluginList()`. The plugins the assistant creates carry the property `room99Assistant=<tag>`, so applying again updates them instead of stacking duplicates. The assistant never mutes anything.

## Contract additions (add them to CONTRATO.md)

| Name | Arguments | Returns |
|---|---|---|
| `assistantAnalyze` | — | `{ analysis, report }` \| `{ error }` \| `{ cancelled: true }` (when it finishes, which can take a while) |
| `assistantApply` | `payload` or `payload[]` (a suggestion's `apply`) | `{ ok, message, undo, state }` \| `{ error }` (`undo` is another payload, or an array of them) |
| `assistantCancel` | — | `null` |

Event `"assistantProgress"`: `{ progress: 0..1, label: "Escuchando «Mi voz» (2 de 6)" }`.

`apply` payloads (values in real units):
- `{ op:"setTrack", trackId, prop:"volume"|"pan", value }`
- `{ op:"pedal", trackId, type:"eq"|"compressor", tag, values }`: creates the tagged pedal, or updates it if it already exists. EQ: `loFreq loGain loQ midFreq1 midGain1 midQ1 midFreq2 midGain2 midQ2 hiFreq hiGain hiQ` (Hz, dB, Q). Compressor: `threshold` (dB), `ratio` (N:1, where 100 = limiter), `attack`/`release` (ms), `output` (dB).
- `{ op:"removePedal", trackId, tag }`
- `{ op:"masterChain", eq|null, glue|null, limiter|null }` (EQ and compressor values as above) · `{ op:"removeMasterChain" }`

Report: `{ version, engine:"reglas", summary:[string], cards:[{ id, trackId?, title, kind:"master"|"mine"|"original", status:"ok"|"warn"|"bad", headline, note, metrics:[{label,value}], bands:{low,lowMid,mid,presence,air}, loudness? (master), suggestions:[{ id, title, text, reason, impact:"alto"|"medio"|"bajo", apply|null }] }] }`.
Analysis: `{ version, session, seconds, sampleRate, targets:{lufs:-14,truePeak:-1}, tracks:[{ id,name,kind,role,volume,pan,mute,solo,audible,source:"render"|"clips"|"empty"|"error", faderGain, pedals, assistantPedals, lufs, peak, rms, crest, activeSeconds, levels:{p10,p50,p80,p90}, bands, recordingPeak }], balances:[{ trackId, role, balance, referenceId, referenceName, referenceBalance, gap, rule }], vocal:{ trackId, presenceBalance, overallBalance, maskedFraction, loudestPresenceTrackId, loudestPresenceTrackName, originalAudibleId }|null, mix:{ empty, pre, post, postMeasured, bands, levels, master:{ volumeDb, plugins, chain } } }`. A future LLM would receive `analysis` and return a `report` with the same shape.

The rules (all thresholds are in `Assistant.cpp`):
- **Level against the original**: compares my track against what plays with it. The reference is how the original stem of the same role sits against the other originals at 0 dB. With no original vocal, the reference is −1 dB.
- **Low cut**: on my vocal when the graves band is above −14 dB (EQ low shelf at 90 Hz, −12 dB), or on my guitar when it is above −10 dB (80 Hz, −10 dB).
- **Spotlight** (a solo without one): op `spotlight` { clipId, values }, so that while it plays it sits 5 dB over my other tracks, 9 over the original's voice, 11 over its guitars and 1 over the band. With a spotlight its level is no longer compared with the record.
- **Original vocal**: when it sounds less than 6 dB under mine, down to 8 dB under it.
- **Guitar** (the measures already include its pedals): tone EQ (body at 300 Hz: +4 dB between −24 and −16 dB (under that there is nothing to lift: a solo played high up), −3 dB when it is 4 dB over the mids; presence at 3 kHz: −3 dB over the mids, +3 dB when 13 dB under; fizz at 7 kHz: −3 dB over −12 dB). For a **solo** (lead/solo/punteo/requinto/arreglo/riff in the name) also: compressor for sustain, delay in time with the song and reverb, each only if the track has none; it is not panned away from the centre; without a reference its level follows the vocal's rule.
- **Compressor on the vocal**: when p90−p10 is above 12 dB or the crest factor is above 18 dB.
- **Presence masking**: when the music is more than 3 dB louder in 2–5 kHz in at least 45 % of the frames where I sing. The fix is +3 dB at 3 kHz on the vocal and −2.5 dB on the loudest track in that band.
- **Recording checks**: a recording that hit the top (≥ −0.3 dBFS) or was recorded too quietly (< −30 dBFS) gets advice only, with no apply.
- **Pan**: an instrument of mine that sits in the centre gets pan ±30.
- **Audible original vocal**: suggests lowering it to −15 dB.
- **Master**: a chain that reaches −14 LUFS / −1 dBTP. If the chain already exists, a fine adjustment instead.

## Integration steps (I did not touch any existing file)

1. **CMakeLists.txt**: `file(GLOB ROOM99_SOURCES CONFIGURE_DEPENDS source/*.cpp source/*.h source/assistant/*.cpp source/assistant/*.h)`
2. **MainComponent.cpp**: add `#include "assistant/Assistant.h"`. In `createBrowserOptions()`, before the `return`:
   ```cpp
   auto assistant = std::make_shared<room99::assistant::Assistant> (s, [this] (const juce::Identifier& id, const juce::var& v) { emitToUi (id, v); });
   ```
   Then add these to the chain of `.withNativeFunction(...)` calls:
   ```cpp
   .withNativeFunction ("assistantAnalyze", [assistant] (const Args&, Completion done) { assistant->analyse (std::move (done)); })
   .withNativeFunction ("assistantApply",   [assistant] (const Args& a, Completion done) { done (assistant->apply (argAt (a, 0))); })
   .withNativeFunction ("assistantCancel",  [assistant] (const Args&, Completion done) { assistant->cancel(); done (juce::var()); })
   ```
   Change `exportWav` so that it does not render while the assistant is rendering:
   ```cpp
   .withNativeFunction ("exportWav", [&s, assistant] (const Args&, Completion done)
   {
       if (assistant->isBusy()) { auto* o = new juce::DynamicObject(); o->setProperty ("error", juce::String::fromUTF8 ("Espera a que termine el Asistente.")); done (juce::var (o)); return; }
       s.exportWav (std::move (done));
   })
   ```
   The browser's lambdas own the Assistant, which is destroyed with the browser (before `session`), and that destruction cancels any analysis in progress. Session does not change.
3. **index.html**: add `<link rel="stylesheet" href="assistant.css">` after `styles.css`.
4. **app.js**: add `import { toggleAssistant } from './assistant.js';`, then replace `el.btnAssist.addEventListener('click', () => toast('Muy pronto'));` with `el.btnAssist.addEventListener('click', toggleAssistant);`.

## Verified
- `Assistant.cpp` compiles with the project's flags (MSVC /W4) with 0 errors and 0 warnings. All the Tracktion/JUCE APIs it uses were checked against the headers in `third_party`.
- UI: the mock in headless Edge at 1440×900, 1x → `docs/capturas/asistente-mock.png` (panel open after "Analizar mezcla"). The page used was a scratch copy of `ui/` with the `<link>` and a call to `openAssistant()`.
- Not tested yet: the real engine (no build or app run, because another agent owns them).

## Limits of v1
- Muted tracks are measured from their files, with no pedals and ignoring clip speed or stretch. A mono file is spread to both channels with the pan law.
- The roles (voz, guitarra, piano…) come from the track name.
- Tracktion's compressor is not a brickwall limiter, so the true peak is checked by analysing again, which suggests the fine adjustment.
- The analysis costs one render per audible track plus a sum of the mix. The app doesn't play during it.
- Undo is per suggestion and lasts only while the panel is open.

## "Que suene como la original" (v2)

The panel has two tabs: **Que suene como la original** (the default) and **Para plataformas** (the v1 report above). Both come from the same `assistantAnalyze` run.

It needs the maqueta separated into parts (see "Maqueta separada con IA" in CONTRATO.md). Each of my tracks with sound is paired with one part by its name: voz → Voz, guitarra → Guitarra rítmica (or Guitarra lead when the name says lead/solo/punteo/requinto/arreglo/riff, falling back to the other guitar part), bajo → Bajo, piano/teclado → Piano, batería → Batería. The virtual drummer's track counts as mine.

The part is measured **only in the passage I play** (`referenceFor`, ±1 s), not over the whole song. If the AI left a solo in the other guitar part (6 dB louder there), that one is the reference and the tone is copied with a tighter limit (4 dB). A part that is silent there gives no comparison. `partial` = the part also plays a good while elsewhere, so its stereo place is not used.

**Analysis changes**
- A sixth band, `brilliance` (5–8 kHz), so the curves have Graves, Cuerpo, Medios, Presencia, Brillo and Aire.
- The maqueta with parts is a **bus**: it is rendered together with its parts (they play into it), it goes into the mix, and it has no card or balance of its own. A part rendered alone is silent in Tracktion, so each part is read from its own file through its fader and the maqueta's fader. Before this, the parts measured as silence in "Para plataformas".
- Per track: `stem`, `bus`, `place` (−1..1, as a pan position from the channels' energy), `correlation` (1 = mono, below 0.5 = wide) and `decay` (median dB a loud moment falls in 300 ms; lower = more reverb, a rough estimate).
- `analysis.match`: `[{ trackId, name, role, stemId, stemName, stem, volume, pan, mineBands, stemBands, balance, referenceBalance, gap, minePlace, stemPlace, mineCorrelation, stemCorrelation, mineDecay, stemDecay, space, current:{ eq, reverb, doubler } }]`. The level `gap` compares my track against what sounds with it with how the part sits against the other parts at 0 dB (the record). `current` holds the values of the pedals an earlier "Igualar" left, so the next one adds to them.

**Report**: `report.match = [{ id:"match:<trackId>", trackId, title, role, versus, stem, curves:{ mine[6], original[6] }, diff[6], metrics:[{ label, value, ok }] (Volumen, Brillo, Ambiente or Reverb, Anchura or Lugar), changes, plan:{ eq, volume, reverb, doubler, pan } }]`, the plan at 100 %:
- `eq`: `{ values (freqs and Q), base, delta }` for the tagged EQ `match`: low shelf 120 Hz, mid 1 at 3 kHz (or 1 kHz when the mids differ more) on the pedal's "Presencia" knob, mid 2 at 350 Hz (body), high shelf 6.5 kHz. Each gain is `base + delta × amount`, clamped to ±12 dB. Only when some band differs by 1.5 dB or more.
- `volume`: `{ now, delta }`, when the gap is 1.5 dB or more.
- `reverb`: `{ room, base, delta }` for the tagged reverb `matchverb`, when my take dies away 3 dB faster than the part (or to lower one it already put in).
- `pan`: `{ now, delta, where | wide }`, when the part sits elsewhere, or is wide while mine is mono and centred.
- `doubler`: `{ values, base, delta }` for the tagged Doblador `matchdouble`, when the singer is 2.5 dB wider than my take.

**The space around a voice** (`compareSpace`, only for my vocal tracks with a separated `voz`): energy of centre and sides every 10 ms, 200 Hz to 7 kHz, of my track as it sounds (pedals included) and of the singer alone.
- *Ambiente*: what is left 0.2–0.32 s and 0.4–0.6 s after each phrase ends, in dB below it (median; at least 4 phrases each, otherwise the old `decay` rule applies). It is read at the sides only when the record's ambience is stereo: the hiss and the bedroom of a mono microphone sit in the centre and would pass for reverb. To choose the reverb, my take is run through four rooms and the room and amount whose tails come closest win, so the plan already counts the pedals that are there.
- *Anchura*: sides against centre while both sing loud. The Doblador's level comes from the missing side energy, after the one the reverb adds.
- `space = { phrases, mineTail[2], stemTail[2], mineWidth, stemWidth, room, wet, doubler }`. Measured on a real take (A Different Kind of Happiness): tails −22/−28 dB → −16.5/−24.5 (singer −16.8/−23.7) and width −15.1 dB → −7.5 to −9.9 (singer −9.0).

The panel scales the plan with **"Qué tanto"** (10–100 %, 70 % by default), sends it to `assistantApply` as an array, and keeps the combined undo. `assistantApply` now also accepts `{ op:"pedal", type:"reverb", tag, values:{ room, wet } }` and `{ op:"pedal", type:"doubler", tag, values:{ level, width, delay (ms), centre } }` (0..1).

**Not checked yet**: real songs and real takes. It was tested with a synthetic song: a guitar made 6 dB quieter and darker came out as −5 dB and −12 dB of brightness, and after "Igualar" at 100 % the volume read "igual" and brightness −6 dB; a bass panned left and with reverb was moved back to the centre. The reverb reading barely moved with that song, so its threshold still needs real material.
