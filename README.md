# The Magic Music Board

A circuit that plays a note based on your hand's position. Set a reference point, move your hand up or down, and listen as the pitch changes with every centimeter of movement.

## What It Does

The Magic Music Board lets you control pitch through physical movement. Once you power it on, the circuit locks in your starting position as (0,0). From there, moving your hand up or down changes the pitch – each centimeter of vertical movement equals one semitone. Move up 12cm and you've jumped an octave.

The built-in speaker plays whatever note your hand position corresponds to, giving you a hands-on way to explore pitch and create music through gesture.

## How It Works

1. **Calibration** – When powered up, the circuit records your current hand position as the reference point (0,0).

2. **Position Tracking** – An inertial measurement unit (IMU) continuously measures where your hand is relative to that starting position.

3. **Height to Pitch** – The magic formula is simple: 1cm vertical movement = 1 semitone. Your height above or below the reference point directly determines the pitch.

4. **Audio Output** – The board's speaker converts these measurements into sound. Move your hand, and the pitch changes in real time.

5. **Play** – Move your hand around freely and create melodies based on your movements.

## Getting Started

Check the `platformio.ini` for your board configuration. Make sure your IMU is properly calibrated before you start playing around with it so the pitch tracking is accurate.

## Use Cases

- Build intuition for how pitch relates to physical height
- Create experimental or improvisational soundscapes
- Explore theremin-like instrument control using motion sensors
- Just have fun with gesture-based music

---

**Note:** Sound quality and accuracy improve with proper IMU calibration and a stable reference position.
