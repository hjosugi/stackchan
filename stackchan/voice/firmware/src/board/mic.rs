//! Audio hardware is owned by one task. The two codecs share BCLK and WS.
//! Drop the receiver before playback and flush the warm-up period afterwards.
use super::{bus, delay, sys::*};
use crate::{
    listen::{scaled, WakeFilter, FRAME},
    Result,
};
use alloc::{vec, vec::Vec};
use core::{
    mem::{size_of_val, zeroed},
    ptr,
};
use m5drivers_rs::{Aw88298, AW88298_DEFAULT_ADDR};

struct Channel(i2s_chan_handle_t, bool);
impl Drop for Channel {
    fn drop(&mut self) {
        unsafe {
            if self.1 {
                i2s_channel_disable(self.0);
            }
            i2s_del_channel(self.0);
        }
    }
}
impl Channel {
    fn new(pdm: bool, tx: bool) -> Result<Self> {
        let mut cfg = unsafe { SDK_I2S };
        cfg.id = if pdm || tx { I2S_NUM_0 } else { I2S_NUM_1 };
        cfg.dma_desc_num = 6;
        cfg.dma_frame_num = 256;
        let mut ch = ptr::null_mut();
        let status = unsafe {
            if tx {
                i2s_new_channel(&cfg, &mut ch, ptr::null_mut())
            } else {
                i2s_new_channel(&cfg, ptr::null_mut(), &mut ch)
            }
        };
        if status != 0 || ch.is_null() {
            return Err("i2s_alloc");
        }
        Ok(Self(ch, false))
    }
    fn start(&mut self) -> Result<()> {
        if unsafe { i2s_channel_enable(self.0) } != 0 {
            return Err("i2s_enable");
        }
        self.1 = true;
        Ok(())
    }
    fn standard(&mut self, tx: bool, sample_rate: u32) -> Result<()> {
        let mut c: i2s_std_config_t = unsafe { zeroed() };
        c.clk_cfg = unsafe { SDK_I2S_CLOCK };
        c.clk_cfg.sample_rate_hz = sample_rate;
        c.slot_cfg = unsafe { SDK_I2S_SLOT };
        c.gpio_cfg.mclk = if tx { -1 } else { 0 };
        c.gpio_cfg.bclk = 34;
        c.gpio_cfg.ws = 33;
        c.gpio_cfg.dout = if tx { 13 } else { -1 };
        c.gpio_cfg.din = if tx { -1 } else { 14 };
        if unsafe { i2s_channel_init_std_mode(self.0, &c) } != 0 {
            return Err("i2s_standard");
        }
        self.start()
    }
}

pub struct MicInput {
    channel: Channel,
    pub pdm: bool,
    raw: Vec<i16>,
    offset: i32,
}
impl MicInput {
    pub fn open(pdm: bool) -> Result<Self> {
        let mut channel = Channel::new(pdm, false)?;
        if pdm {
            let mut c: i2s_pdm_rx_config_t = unsafe { zeroed() };
            c.clk_cfg = unsafe { SDK_PDM_CLOCK };
            c.clk_cfg.dn_sample_mode = I2S_PDM_DSR_16S;
            c.slot_cfg = unsafe { SDK_PDM_SLOT };
            c.slot_cfg.slot_mask = I2S_PDM_SLOT_RIGHT;
            c.gpio_cfg.clk = 8;
            c.gpio_cfg.__bindgen_anon_1.din = 9;
            if unsafe { i2s_channel_init_pdm_rx_mode(channel.0, &c) } != 0 {
                return Err("i2s_pdm");
            }
            channel.start()?;
        } else {
            // CoreS3 ES7210, two microphones, 16-bit I2S.
            bus::write(0x40, 0, 0xff)?;
            delay(5);
            bus::configure(
                0x40,
                &[
                    (0, 0x41),
                    (1, 0x1f),
                    (6, 0),
                    (7, 0x20),
                    (8, 0x10),
                    (9, 0x30),
                    (10, 0x30),
                    (0x20, 0xa),
                    (0x21, 0x2a),
                    (0x22, 0xa),
                    (0x23, 0x2a),
                    (2, 0xc1),
                    (4, 1),
                    (5, 0),
                    (0x11, 0x60),
                    (0x40, 0x42),
                    (0x41, 0x70),
                    (0x42, 0x70),
                    (0x43, 0x1b),
                    (0x44, 0x1b),
                    (0x45, 0),
                    (0x46, 0),
                    (0x47, 0),
                    (0x48, 0),
                    (0x49, 0),
                    (0x4a, 0),
                    (0x4b, 0),
                    (0x4c, 0xff),
                    (1, 0x14),
                ],
            )?;
            channel.standard(false, 16000)?;
        }
        Ok(Self {
            channel,
            pdm,
            raw: vec![0; if pdm { FRAME } else { 2 * FRAME }],
            offset: 0,
        })
    }
    pub fn read(&mut self, out: &mut [i16; FRAME], gain: u16) -> Result<()> {
        let mut n = 0;
        let len = size_of_val(&self.raw[..]);
        if unsafe {
            i2s_channel_read(
                self.channel.0,
                self.raw.as_mut_ptr().cast(),
                len,
                &mut n,
                250,
            )
        } != 0
            || n != len
        {
            return Err("mic_timeout");
        }
        if crate::listen::flat_line(&self.raw) {
            out.fill(0);
            self.offset = 0;
            return Ok(());
        }
        // Q4 running DC correction, followed by the saved software gain.
        for (chunk, output) in
            self.raw
                .chunks_exact(2)
                .zip(out.chunks_mut(if self.pdm { 2 } else { 1 }))
        {
            let sum = i32::from(chunk[0]) + i32::from(chunk[1]);
            self.offset -= ((sum << 3) + self.offset + 16) >> 5;
            let bias = (self.offset + 8) >> 4;
            for (sample, dst) in chunk.iter().zip(output) {
                let s = if self.pdm {
                    i32::from(*sample)
                } else {
                    (sum + 1) >> 1
                };
                *dst = scaled((bias + s).clamp(-32768, 32767) as i16, gain);
            }
        }
        Ok(())
    }
}
impl Drop for MicInput {
    fn drop(&mut self) {
        if !self.pdm {
            let _ = bus::write(0x40, 0, 0xff);
        }
    }
}

pub struct Wake {
    list: *mut srmodel_list_t,
    api: &'static esp_wn_iface_t,
    model: *mut model_iface_data_t,
    work: Vec<i16>,
    warmup: WakeFilter,
}
impl Wake {
    pub fn open() -> Option<Self> {
        // SAFETY: model partition verified at flash time. The list owns the name
        // until after model destruction. Each detect call receives one full frame.
        unsafe {
            let list = esp_srmodel_init(c"model".as_ptr());
            if list.is_null() {
                return None;
            }
            let load = || {
                let name = esp_srmodel_filter(list, c"wn".as_ptr(), c"histackchan".as_ptr());
                if name.is_null() {
                    return None;
                }
                let api = esp_wn_handle_from_name(name).as_ref()?;
                let (size, channels, rate, destroy) = (
                    api.get_samp_chunksize?,
                    api.get_channel_num?,
                    api.get_samp_rate?,
                    api.destroy?,
                );
                api.detect?;
                let model = api.create?(name.cast(), DET_MODE_90);
                if model.is_null() {
                    return None;
                }
                if size(model) != FRAME as i32 || channels(model) != 1 || rate(model) != 16000 {
                    destroy(model);
                    return None;
                }
                Some(Self {
                    list,
                    api,
                    model,
                    work: vec![0; FRAME],
                    warmup: WakeFilter::restarting(),
                })
            };
            let wake = load();
            if wake.is_none() {
                esp_srmodel_deinit(list)
            }
            wake
        }
    }
    pub fn reset(&mut self) {
        // ESP-SR 2.4.0 model_clean crashes in dl_convq_queue_bzero with
        // wn9_histackchan. Flush the context through detect(), as in 0.7.18.
        self.warmup = WakeFilter::restarting();
    }
    pub fn hear(&mut self, audio: &[i16; FRAME]) -> bool {
        self.work.copy_from_slice(audio);
        let hit = unsafe { self.api.detect.unwrap()(self.model, self.work.as_mut_ptr()) }
            == WAKENET_DETECTED;
        self.warmup.accept(hit)
    }
}
impl Drop for Wake {
    fn drop(&mut self) {
        unsafe {
            self.api.destroy.unwrap()(self.model);
            esp_srmodel_deinit(self.list)
        }
    }
}

/// Play signed mono PCM. Bound both rate and software gain independently of
/// remote input. Feed a final silence buffer before turning the amplifier off.
pub fn play(pcm: &[i16], rate: u32, volume: u8, mut meter: impl FnMut(u8)) -> Result<()> {
    if !matches!(rate, 8000 | 16000 | 22050 | 24000 | 32000 | 44100 | 48000)
        || pcm.len() > rate as usize * 45
    {
        return Err("audio_format");
    }
    let mut channel = Channel::new(false, true)?;
    channel.standard(true, rate)?;
    let mut amp = Aw88298::new(bus::Wire, AW88298_DEFAULT_ADDR);
    let result = (|| {
        amp.configure_speaker(rate).map_err(|_| "speaker")?;
        let mut stereo = vec![0i16; 1024];
        let gain = i32::from(volume.min(80));
        for src in pcm.chunks(FRAME).chain(core::iter::once(&[][..])) {
            stereo.fill(0);
            let mut peak = 0;
            for (&sample, dst) in src.iter().zip(stereo.chunks_exact_mut(2)) {
                peak = peak.max(sample.unsigned_abs());
                dst.fill((i32::from(sample) * gain / 100) as i16);
            }
            let mut n = 0;
            let len = size_of_val(&stereo[..]);
            if unsafe { i2s_channel_write(channel.0, stereo.as_ptr().cast(), len, &mut n, 400) }
                != 0
                || n != len
            {
                return Err("speaker_timeout");
            }
            meter((peak / 150).min(100) as u8);
        }
        delay(1600000 / rate + 10);
        Ok(())
    })();
    let _ = amp.power_off();
    meter(0);
    result
}
