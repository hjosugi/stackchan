//! 16 kHz, mono, little-endian PCM. The caller owns both buffers.
#![forbid(unsafe_code)]

const RATE: usize = 16_000;
const HEADER: usize = 44;
const MAX_SAMPLES: usize = 20 * RATE;
const BASE64: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

pub fn encoded_len(samples: usize, base64: bool) -> Option<usize> {
    if !(1..=MAX_SAMPLES).contains(&samples) {
        return None;
    }
    let len = HEADER + samples * 2;
    Some(if base64 { len.div_ceil(3) * 4 } else { len })
}

fn header(len: usize) -> [u8; HEADER] {
    let mut wav = *b"RIFF....WAVEfmt \x10\0\0\0\x01\0\x01\0........\x02\0\x10\0data....";
    wav[4..8].copy_from_slice(&(36 + len as u32).to_le_bytes());
    wav[24..28].copy_from_slice(&(RATE as u32).to_le_bytes());
    wav[28..32].copy_from_slice(&(2 * RATE as u32).to_le_bytes());
    wav[40..44].copy_from_slice(&(len as u32).to_le_bytes());
    wav
}

fn base64_into(src: &[u8], dst: &mut [u8]) {
    for (input, output) in src.chunks(3).zip(dst.as_chunks_mut::<4>().0) {
        let a = input[0] as usize;
        let b = input.get(1).copied().unwrap_or(0) as usize;
        let c = input.get(2).copied().unwrap_or(0) as usize;
        output[0] = BASE64[a >> 2];
        output[1] = BASE64[((a & 3) << 4) | (b >> 4)];
        output[2] = if input.len() > 1 {
            BASE64[((b & 15) << 2) | (c >> 6)]
        } else {
            b'='
        };
        output[3] = if input.len() > 2 {
            BASE64[c & 63]
        } else {
            b'='
        };
    }
}

pub fn write(pcm: &[u8], dst: &mut [u8], base64: bool) -> Option<usize> {
    if !pcm.len().is_multiple_of(2) {
        return None;
    }
    let len = encoded_len(pcm.len() / 2, base64)?;
    let dst = dst.get_mut(..len)?;
    let wav = header(pcm.len());
    if base64 {
        // The first PCM byte completes the header's last group of three.
        // Write straight into the JSON request, without a second full WAV buffer.
        let mut first = [0u8; HEADER + 1];
        first[..HEADER].copy_from_slice(&wav);
        first[HEADER] = pcm[0];
        let (prefix, body) = dst.split_at_mut(first.len() / 3 * 4);
        base64_into(&first, prefix);
        base64_into(&pcm[1..], body);
    } else {
        dst[..HEADER].copy_from_slice(&wav);
        dst[HEADER..].copy_from_slice(pcm);
    }
    Some(len)
}

pub fn sum_squares(samples: &[i16]) -> u64 {
    samples
        .iter()
        .map(|&v| {
            let x = i32::from(v);
            (x * x) as u64
        })
        .sum()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn size_and_bounds() {
        assert_eq!(encoded_len(0, true), None);
        assert_eq!(encoded_len(usize::MAX, false), None);
        assert_eq!(encoded_len(MAX_SAMPLES, false), Some(640044));
        assert_eq!(encoded_len(MAX_SAMPLES, true), Some(853392));
        assert_eq!(encoded_len(MAX_SAMPLES + 1, true), None);
        let mut dst = [99; 61];
        assert_eq!(write(&[1, 2], &mut dst, true), None);
        assert_eq!(write(&[1, 2, 3], &mut dst, false), None);
        assert_eq!(dst, [99; 61]);
        assert_eq!(write(&[1, 2], &mut dst, false), Some(46));
        assert_eq!(&dst[44..47], &[1, 2, 99]);
        assert_eq!(sum_squares(&[i16::MIN, i16::MAX, -1, 0]), 2147418114);
    }
}
