# Scoring rules

Status: **approved by the user 2026-12-12** (task T-004). These are GoldenNote's own
rules. Every number marked *(tunable)* is a field in `karaoke::ScoringConfig`, so it can
change after the first console tests without touching the logic.

## What is scored

- Each singer is scored against one **track**: in a duet, the part chosen in song setup;
  in a solo song, all singers sing the same track and are scored separately.
- Every singer can reach **10 000 points** in every song, however long or short it is.
- Note types (from the chart):

  | Type | Chart | Scored on | Weight per second |
  | --- | --- | --- | --- |
  | Normal | `:` | pitch | 1 |
  | Golden | `*` | pitch | 2 |
  | Rap | `R` | voice only (any pitch) | 1 |
  | Golden rap | `G` | voice only | 2 |
  | Freestyle | `F` | not scored, not counted | 0 |

## Points

- **Note points: 9 000.** Shared out by weight × length: a note worth twice as much
  weight-time as another gives twice the points. A singer earns a note's points in
  proportion to how much of it they sang right (below).
- **Phrase bonus: 1 000.** Shared equally among the phrases (lyric lines) that contain at
  least one scored note. A phrase pays its share by how well it was sung (its
  *accuracy*: the weighted share of its notes sung right):
  - accuracy 40 % or less: nothing; 90 % or more: the full share;
  - in between: in a straight line *(tunable: 40 %, 90 %)*.
  This rewards finishing phrases cleanly, not only hitting single notes.
- The score shown while singing is the points earned so far, rounded down. The final
  score is rounded to the nearest whole point. Nothing is ever taken away.

## When a moment of singing counts

The pitch detector produces a frame every 5 ms with the time, pitch, confidence and
loudness (`PitchFrame`). Each frame covers the 5 ms around its time.

1. **Time:** the frame's time is moved onto the song's clock with the singer's latency
   offset (from calibration, T-009): `song_time = frame.t_s + offset_s`. A frame counts
   towards the note being sung at that moment.
2. **Attack grace:** the first 60 ms of each note *(tunable)* is not counted at all
   (neither right nor wrong), so a slightly late start costs nothing. The grace is never
   more than a third of the note.
3. **Pitched notes:** a frame is *right* when it is voiced, its confidence is at least
   0.5 *(tunable)*, and its pitch is close enough to the note's:
   - the distance is measured in semitones **ignoring the octave** (D-019): singing an
     octave lower or higher is as good as the written note;
   - within the difficulty's tolerance: full credit; from there to 0.5 semitone further:
     partial credit, falling in a straight line to nothing *(tunable)*.

   | Difficulty | Full credit within | No credit beyond |
   | --- | --- | --- |
   | Easy | ±1.5 semitones | ±2.0 |
   | Normal | ±1.0 | ±1.5 |
   | Hard | ±0.5 | ±1.0 |

4. **Rap notes:** a frame is right when the singer is loud enough: at least −40 dBFS
   *(tunable)*, pitch ignored.
5. A note's **sung share** = credited time ÷ counted time (length minus grace), at most
   1. Missing frames (a gap in the mic) count as silence.

## Details settled while building it (T-004)

- **Edges:** a frame has one pitch, so one that straddles two notes can only be right
  for one of them. A real perfect run scores a little under 10 000 (9 964 in the
  synthetic test). That is accepted.
- **Overlapping notes:** each moment belongs to the note that started last; an earlier
  note ends where the next scored note starts. A note completely covered by another
  (same start) is not scored. Points are shared by the trimmed lengths.
- **Phrase accuracy** is weighted by weight × the note's whole length (grace included).
- **Hit stretches** start after the grace. Any frame earning credit (partial too) fills
  the bar.
- A phrase is **finished** when a frame passes the end of its last note, or when the song
  ends.
- Two more config fields: `frame_s` (0.005 s; must equal the pitch detector's hop,
  `PitchConfig` hop ÷ sample rate) and `max_hit_stretches` (32 per note).
- Example: a singer 0.75 semitone off scores 10 000 on Easy and Normal and 4 700 on Hard
  (half credit on notes plus part of the phrase bonus); 1.25 semitones off scores
  10 000 / 4 700 / 0.

## Ratings

The results screen shows a word for the final score *(tunable, our own words)*:

| Score | Rating |
| --- | --- |
| 9 000+ | Legendary |
| 7 500+ | Brilliant |
| 6 000+ | Strong |
| 4 000+ | Not bad |
| 2 000+ | Getting there |
| below | Warming up |

When a phrase ends, the karaoke screen may flash a word for it: 90 %+ "Perfect", 70 %+
"Great", 50 %+ "Good", otherwise nothing *(tunable)*.

## What the scorer gives the karaoke screen

- The running score and the final score for each singer.
- For each note, the stretches sung right (start and end time), so the note bar can be
  filled in where it was hit.
- The sung pitch line, moved by whole octaves to sit nearest the current note, so it is
  drawn next to the note being sung (display only; scoring already ignores octaves).
- Each finished phrase's accuracy (for the phrase word and the bonus).

## Rules for the code

- **If the points change** (weights, tolerances, grace, bonus, or which frames count), raise
  the scoring number in `src/app/high_scores.cpp`. Old high scores then no longer compete
  with new ones.

- `src/karaoke/scoring.*`: std only, no console headers, no allocation per frame once a
  song has started.
- Fed frames in time order while the song plays; the final result must equal scoring all
  the frames at once afterwards (a test checks this).
- Same input, same result, on every machine.
