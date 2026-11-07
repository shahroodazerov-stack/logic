# P006 fixtures

These files are redistributable, deterministic inputs for the P006 workload corpus. They contain no Apple Loops, Producer Packs, commercial samples, or other licensed content. Hashes are pinned in [`../contract.json`](../contract.json); the P006 gate refuses a fixture whose bytes, size, or path differ.

| File | SHA-256 | Bytes |
| --- | --- | --- |
| `tone_1k_48k_2s.wav` | `7d4122a2695744413b9f0336f767a903a73118df842575d3d1f6c9b5141c7d22` | 384044 |
| `click_120_48k_2s.wav` | `55e85bb6eac4f31f98568309bf1af49e6b1db982b975533db69a06c543a2ece3` | 192044 |
| `c_major_120.mid` | `9ed4048a8063852be4a321efc382143c6abc99e5dac17a0615d1c3492758eb92` | 69 |
| `reference_2s_25fps.mp4` | `041e67ea4ac335115262a04a37aca5cf46706290fe5164a1f94c31603b1c65b9` | 187308 |

## Regeneration

The WAV and MP4 fixtures were generated with ffmpeg 9.0. Byte identity across ffmpeg builds is not guaranteed; the committed bytes are authoritative and the gate checks them directly.

```bash
ffmpeg -y -f lavfi -i "sine=frequency=1000:sample_rate=48000:duration=2" \
  -af "volume=-18dB" -ac 2 -c:a pcm_s16le -fflags +bitexact -flags:a +bitexact \
  tone_1k_48k_2s.wav

ffmpeg -y -f lavfi -i "aevalsrc='if(lt(mod(t,0.5),0.002),0.5,0)':s=48000:d=2" \
  -ac 1 -c:a pcm_s16le -fflags +bitexact -flags:a +bitexact \
  click_120_48k_2s.wav

ffmpeg -y -f lavfi -i "testsrc2=size=640x360:rate=25:duration=2" \
  -f lavfi -i "sine=frequency=440:sample_rate=48000:duration=2" \
  -c:v libx264 -preset veryfast -pix_fmt yuv420p -c:a aac -shortest \
  -fflags +bitexact -flags:v +bitexact -flags:a +bitexact -movflags +faststart \
  reference_2s_25fps.mp4
```

`c_major_120.mid` is a format-1 file with 480 PPQ, a 500000-microsecond tempo event (120 BPM), and four quarter notes C4-D4-E4-G4 at ticks 0/480/960/1440. It is reproduced by the byte-exact writer below:

```python
import struct

def vlq(n):
    b = [n & 0x7f]
    n >>= 7
    while n:
        b.append((n & 0x7f) | 0x80)
        n >>= 7
    return bytes(reversed(b))

events = []
for i, pitch in enumerate((60, 62, 64, 67)):
    events += [(i * 480, bytes([0x90, pitch, 100])),
               (i * 480 + 480, bytes([0x80, pitch, 0]))]
events.sort(key=lambda item: item[0])

previous = 0
data = b"\x00\xff\x51\x03\x07\xa1\x20"
for tick, message in events:
    data += vlq(tick - previous) + message
    previous = tick
data += b"\x00\xff\x2f\x00"

out = (b"MThd" + struct.pack(">IHHH", 6, 0, 1, 480)
       + b"MTrk" + struct.pack(">I", len(data)) + data)
open("c_major_120.mid", "wb").write(out)
```

## Licence

The generated signals, MIDI fixture, and synthetic movie are released under CC0-1.0. They are original test material, not copies of any Apple or third-party asset.
