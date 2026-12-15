# Product film

`film.html` draws every frame of the 80-second film. Robot motion, counters and charts are read from recorded QNX runs (`data/`, plus one run captured for the terminal scene). The dashboard scenes show the real dashboard. The voice and the score are AI-generated (ElevenLabs). The robot is a simulated model and timing is virtualized.

1. The captured `warden` run and its console output are in `capture/` (`film_warden.jsonl`, `session.json`).
2. Put the voice lines (`vo1.mp3` to `vo8.mp3`) and `music.mp3` in `video/build/`, and run `npm i three@0.170` there.
3. From the repo root: `python -m http.server 8766`, then `node video/render.mjs film 4 30` and `python video/mix.py`.
4. Join `video/build/frames/%05d.jpg` (30 fps) and `video/build/mix.wav` with ffmpeg.

`threadwarden-film.srt` holds the captions.
