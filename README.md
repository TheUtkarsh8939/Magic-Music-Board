# 🎵 The Magic Music Board

> *Move it. Don't think about it. Just feel the music.*

Ever wanted to play an instrument without, you know, actually learning an instrument? Say hello to the Magic Music Board – a circuit that translates your hand movements into ethereal musical notes. It's like a theremin had a baby with a motion sensor, and somehow it actually works.

## What's the Magic? ✨

Imagine this: You set down the board, mark your starting position (the sacred 0,0), and now every inch you lift or lower your hand becomes a musical note. Move up? The pitch rises. Move down? It drops. Each centimeter of vertical movement equals one semitone. It's not quite magic, but it *feels* like magic.

The built-in speaker does the rest – turning your chaotic hand flailing into weirdly beautiful melodies. Sometimes they're intentional. Sometimes... they're abstract art.

## How It Works 🎼

1. **Ground Zero** – When you power it up, the circuit initializes your current hand position as the reference point (0,0). This is your musical home.

2. **IMU to the Rescue** – An inertial measurement unit (IMU) constantly watches where you are relative to that starting position. It's like having a musical GPS that measures how high or low you go.

3. **Height = Pitch** – Here's where the magic lives: every 1cm of vertical movement = 1 semitone of musical shift. Go up 12cm, and you've climbed an octave. It's that simple.

4. **Speaker Speaks** – The board's built-in speaker converts all these measurements into actual sound waves. Not MIDI files. Not synthesizers. Just pure, unapologetic audio.

5. **Play** – Move your hand around. Weird sounds come out. You're now a musician.

## Getting Started 🚀

Check the `platformio.ini` for your board configuration, and make sure your IMU is properly calibrated before your first performance. The last thing you want is your theremin playing a completely different song than your hands are trying to make.

## The Vibe 🎸

This is a project that exists at the intersection of "why would you build this?" and "why haven't we built this sooner?" It's perfect for:
- Impressing people at parties (results may vary)
- Creating experimental soundscapes
- Understanding how IMU sensors work in a *weirdly musical* way
- Just messing around with something cool

---

**Disclaimer:** Your neighbors might not appreciate your newfound musical talents. You've been warned.
