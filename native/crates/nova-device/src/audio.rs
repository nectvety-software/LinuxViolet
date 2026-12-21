//! Audio through the raw ALSA kernel uAPI (no alsa-lib, no Alpine).
//!
//! Playback/capture open `/dev/snd/pcmC0D0{p,c}` and negotiate parameters with
//! `SNDRV_PCM_IOCTL_HW_REFINE` + `HW_PARAMS`, then stream frames with
//! `WRITEI/READI_FRAMES`. WAV (RIFF PCM16) is parsed/built here and a sine
//! tone generator makes the player testable without any audio file.
//!
//! The kernel sound driver owns the codec/DSP; this module only implements
//! the standard PCM protocol.

use std::cell::RefCell;
use std::fs::File;
use std::io;
use std::os::fd::AsRawFd;

/* linux/sound/asound.h uAPI, verified against a C probe. */
const SNDRV_PCM_IOCTL_HW_REFINE: u32 = 0xc260_4110;
const SNDRV_PCM_IOCTL_HW_PARAMS: u32 = 0xc260_4111;
const SNDRV_PCM_IOCTL_PREPARE: u32 = 0x4140;
const SNDRV_PCM_IOCTL_WRITEI_FRAMES: u32 = 0x4018_4150;
const SNDRV_PCM_IOCTL_READI_FRAMES: u32 = 0x8018_4151;
const SNDRV_PCM_IOCTL_DRAIN: u32 = 0x4144;
const SNDRV_PCM_IOCTL_DROP: u32 = 0x4143;

const HW_SIZE: usize = 608;
const HW_OFF_MASKS: usize = 4;
const HW_OFF_INTERVALS: usize = 260;
const HW_OFF_RMASK: usize = 512;
const HW_OFF_CMASK: usize = 516;
const HW_OFF_FIFO: usize = 536;
const MASK_BYTES: usize = 32;
const INTERVAL_BYTES: usize = 12;
const FIRST_INTERVAL_PARAM: usize = 8;

const PARAM_SAMPLE_BITS: usize = 8;
const PARAM_FRAME_BITS: usize = 9;
const PARAM_CHANNELS: usize = 10;
const PARAM_RATE: usize = 11;
const PARAM_PERIOD_SIZE: usize = 13;
const PARAM_PERIOD_BYTES: usize = 14;
const PARAM_PERIODS: usize = 15;
const PARAM_BUFFER_SIZE: usize = 17;
const PARAM_BUFFER_BYTES: usize = 18;

const ACCESS_RW_INTERLEAVED: u32 = 3;
const FORMAT_S16_LE: u32 = 2;

pub const PLAYBACK_DEV: &str = "/dev/snd/pcmC0D0p";
pub const CAPTURE_DEV: &str = "/dev/snd/pcmC0D0c";

#[repr(C)]
struct Xferi {
    result: isize,
    buf: *mut u8,
    frames: usize,
}

fn set_mask(hw: &mut [u8; HW_SIZE], mask_index: usize, bits: u32) {
    let base = HW_OFF_MASKS + mask_index * MASK_BYTES;
    hw[base..base + MASK_BYTES].fill(0);
    hw[base..base + 4].copy_from_slice(&bits.to_le_bytes());
}

#[cfg(test)]
fn mask(hw: &[u8; HW_SIZE], mask_index: usize) -> u32 {
    let base = HW_OFF_MASKS + mask_index * MASK_BYTES;
    u32::from_le_bytes(hw[base..base + 4].try_into().unwrap())
}

fn interval_offset(param: usize) -> usize {
    HW_OFF_INTERVALS + (param - FIRST_INTERVAL_PARAM) * INTERVAL_BYTES
}

fn set_interval(hw: &mut [u8; HW_SIZE], param: usize, value: u32) {
    let off = interval_offset(param);
    hw[off..off + 4].copy_from_slice(&value.to_le_bytes());
    hw[off + 4..off + 8].copy_from_slice(&value.to_le_bytes());
    // integer = bit 2 of the flags word.
    hw[off + 8..off + 12].copy_from_slice(&4u32.to_le_bytes());
}

fn set_interval_range(hw: &mut [u8; HW_SIZE], param: usize, min: u32, max: u32) {
    let off = interval_offset(param);
    hw[off..off + 4].copy_from_slice(&min.to_le_bytes());
    hw[off + 4..off + 8].copy_from_slice(&max.to_le_bytes());
    hw[off + 8..off + 12].copy_from_slice(&0u32.to_le_bytes());
}

fn interval_min(hw: &[u8; HW_SIZE], param: usize) -> u32 {
    let off = interval_offset(param);
    u32::from_le_bytes(hw[off..off + 4].try_into().unwrap())
}

fn ioctl<T>(fd: libc::c_int, req: u32, arg: &mut T) -> io::Result<()> {
    // SAFETY: arg points to a valid T and req encodes that T.
    let rc = unsafe { libc::ioctl(fd, req as libc::Ioctl, arg as *mut T) };
    if rc == 0 {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}

pub struct Pcm {
    file: File,
    pub rate: u32,
    pub channels: u32,
    pub period_frames: usize,
    pub buffer_frames: usize,
}

impl Pcm {
    pub fn open(path: &str) -> io::Result<Self> {
        let file = File::options().read(true).write(true).open(path)?;
        Ok(Pcm {
            file,
            rate: 48_000,
            channels: 2,
            period_frames: 1024,
            buffer_frames: 4096,
        })
    }

    pub fn open_playback() -> io::Result<Self> {
        Self::open(PLAYBACK_DEV)
    }

    pub fn open_capture() -> io::Result<Self> {
        Self::open(CAPTURE_DEV)
    }

    /// Negotiates 16-bit interleaved PCM at `rate`/`channels`.
    pub fn set_params(&mut self, rate: u32, channels: u32) -> io::Result<()> {
        let fd = self.file.as_raw_fd();
        let mut hw = [0u8; HW_SIZE];
        // Start from open constraints: masks select our exact format/access,
        // intervals are wildcarded first so unset parameters are not empty,
        // then the values we need are fixed. SNDRV_PCM_IOCTL_HW_PARAMS runs
        // the kernel refiner itself; calling HW_REFINE on a zeroed struct
        // fails with EINVAL because its masks are empty.
        set_mask(&mut hw, 0, 1 << ACCESS_RW_INTERLEAVED);
        set_mask(&mut hw, 1, 1 << FORMAT_S16_LE);
        set_mask(&mut hw, 2, 1);
        for param in FIRST_INTERVAL_PARAM..=19 {
            set_interval_range(&mut hw, param, 0, u32::MAX);
        }
        let frame_bits = 16 * channels;
        set_interval(&mut hw, PARAM_SAMPLE_BITS, 16);
        set_interval(&mut hw, PARAM_FRAME_BITS, frame_bits);
        set_interval(&mut hw, PARAM_CHANNELS, channels);
        set_interval(&mut hw, PARAM_RATE, rate);
        set_interval(&mut hw, PARAM_PERIOD_SIZE, 1024);
        set_interval(&mut hw, PARAM_PERIOD_BYTES, 1024 * frame_bits / 8);
        set_interval(&mut hw, PARAM_PERIODS, 4);
        set_interval(&mut hw, PARAM_BUFFER_SIZE, 4096);
        set_interval(&mut hw, PARAM_BUFFER_BYTES, 4096 * frame_bits / 8);
        ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &mut hw)?;
        self.rate = rate;
        self.channels = channels;
        self.period_frames = interval_min(&hw, PARAM_PERIOD_SIZE).max(1) as usize;
        self.buffer_frames = interval_min(&hw, PARAM_BUFFER_SIZE).max(1) as usize;
        Ok(())
    }

    pub fn prepare(&mut self) -> io::Result<()> {
        let mut dummy = 0u32;
        ioctl(self.file.as_raw_fd(), SNDRV_PCM_IOCTL_PREPARE, &mut dummy)
    }

    pub fn drain(&mut self) -> io::Result<()> {
        let mut dummy = 0u32;
        ioctl(self.file.as_raw_fd(), SNDRV_PCM_IOCTL_DRAIN, &mut dummy)
    }

    pub fn drop_pcm(&mut self) -> io::Result<()> {
        let mut dummy = 0u32;
        ioctl(self.file.as_raw_fd(), SNDRV_PCM_IOCTL_DROP, &mut dummy)
    }

    fn transfer(&mut self, buf: &mut [u8], write: bool) -> io::Result<usize> {
        let frame_bytes = 2 * self.channels as usize;
        let frames = buf.len() / frame_bytes.max(1);
        if frames == 0 {
            return Ok(0);
        }
        let mut x = Xferi {
            result: 0,
            buf: buf.as_mut_ptr(),
            frames,
        };
        let req = if write {
            SNDRV_PCM_IOCTL_WRITEI_FRAMES
        } else {
            SNDRV_PCM_IOCTL_READI_FRAMES
        };
        ioctl(self.file.as_raw_fd(), req, &mut x)?;
        Ok(x.result.max(0) as usize)
    }

    pub fn write_frames(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        self.transfer(buf, true)
    }

    pub fn read_frames(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        self.transfer(buf, false)
    }
}

/* ---------- mixer (SNDRV_CTL) ---------- */

const SNDRV_CTL_IOCTL_ELEM_LIST: u32 = 0xc050_5510;
const SNDRV_CTL_IOCTL_ELEM_INFO: u32 = 0xc110_5511;
const SNDRV_CTL_IOCTL_ELEM_READ: u32 = 0xc4c8_5512;
const SNDRV_CTL_IOCTL_ELEM_WRITE: u32 = 0xc4c8_5513;

const CTL_LIST_SIZE: usize = 80;
const CTL_LIST_USED: usize = 8;
const CTL_LIST_COUNT: usize = 12;
const CTL_LIST_PIDS: usize = 16;
const CTL_ID_SIZE: usize = 64;
const CTL_ID_NUMID: usize = 0;
const CTL_ID_IFACE: usize = 4;
const CTL_ID_NAME: usize = 16;
const CTL_ID_NAME_LEN: usize = 44;
const CTL_INFO_SIZE: usize = 272;
const CTL_INFO_TYPE: usize = 64;
const CTL_INFO_COUNT: usize = 72;
const CTL_INFO_MIN: usize = 80;
const CTL_INFO_MAX: usize = 88;
const CTL_VALUE_SIZE: usize = 1224;
const CTL_VALUE_INT0: usize = 72;
const CTL_INFO_ITEMS: usize = 80;
const CTL_INFO_ITEM: usize = 84;
const CTL_INFO_ENUM_NAME: usize = 88;
const CTL_INFO_ENUM_NAME_LEN: usize = 64;
const CTL_IFACE_MIXER: u32 = 2;
pub const CTL_TYPE_BOOLEAN: u32 = 1;
pub const CTL_TYPE_INTEGER: u32 = 2;
pub const CTL_TYPE_ENUMERATED: u32 = 3;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MixerControl {
    pub numid: u32,
    pub name: String,
    pub type_: u32,
    pub count: u32,
    pub min: i32,
    pub max: i32,
}

fn rd_u32(buf: &[u8], off: usize) -> u32 {
    u32::from_le_bytes(buf[off..off + 4].try_into().unwrap())
}

fn rd_i32(buf: &[u8], off: usize) -> i32 {
    i32::from_le_bytes(buf[off..off + 4].try_into().unwrap())
}

fn cstr(buf: &[u8]) -> String {
    let end = buf.iter().position(|b| *b == 0).unwrap_or(buf.len());
    String::from_utf8_lossy(&buf[..end]).into_owned()
}

/// Parses one snd_ctl_elem_info into a MixerControl.
fn parse_info(id: &[u8], info: &[u8]) -> MixerControl {
    MixerControl {
        numid: rd_u32(id, CTL_ID_NUMID),
        name: cstr(&id[CTL_ID_NAME..CTL_ID_NAME + CTL_ID_NAME_LEN]),
        type_: rd_u32(info, CTL_INFO_TYPE),
        count: rd_u32(info, CTL_INFO_COUNT),
        min: rd_i32(info, CTL_INFO_MIN),
        max: rd_i32(info, CTL_INFO_MAX),
    }
}

pub struct Mixer {
    file: File,
    cache: RefCell<Option<Vec<MixerControl>>>,
}

impl Mixer {
    pub fn open(path: &str) -> io::Result<Self> {
        let file = File::options().read(true).write(true).open(path)?;
        Ok(Mixer {
            file,
            cache: RefCell::new(None),
        })
    }

    pub fn open_default() -> io::Result<Self> {
        Self::open("/dev/snd/controlC0")
    }

    pub fn controls(&self) -> io::Result<Vec<MixerControl>> {
        if let Some(cached) = self.cache.borrow().as_ref() {
            return Ok(cached.clone());
        }
        let fd = self.file.as_raw_fd();
        let mut list = [0u8; CTL_LIST_SIZE];
        ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &mut list)?;
        let count = rd_u32(&list, CTL_LIST_COUNT);
        if count == 0 {
            return Ok(Vec::new());
        }
        if count > 16384 {
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                format!("too many controls ({count})"),
            ));
        }
        let mut ids = vec![0u8; count as usize * CTL_ID_SIZE];
        list[CTL_LIST_PIDS..CTL_LIST_PIDS + 8]
            .copy_from_slice(&(ids.as_mut_ptr() as u64).to_le_bytes());
        list[4..8].copy_from_slice(&count.to_le_bytes());
        ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &mut list)?;
        let used = rd_u32(&list, CTL_LIST_USED).min(count);
        let mut out = Vec::new();
        for i in 0..used as usize {
            let id = &ids[i * CTL_ID_SIZE..(i + 1) * CTL_ID_SIZE];
            let mut info = [0u8; CTL_INFO_SIZE];
            info[..CTL_ID_SIZE].copy_from_slice(id);
            if ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &mut info).is_err() {
                continue;
            }
            out.push(parse_info(id, &info));
        }
        *self.cache.borrow_mut() = Some(out.clone());
        Ok(out)
    }

    pub fn find(&self, name: &str) -> io::Result<MixerControl> {
        self.controls()?
            .into_iter()
            .find(|c| c.name == name)
            .ok_or_else(|| {
                io::Error::new(io::ErrorKind::NotFound, format!("no mixer control {name}"))
            })
    }

    fn read_value(&self, numid: u32) -> io::Result<[u8; CTL_VALUE_SIZE]> {
        let mut value = [0u8; CTL_VALUE_SIZE];
        value[CTL_ID_NUMID..CTL_ID_NUMID + 4].copy_from_slice(&numid.to_le_bytes());
        value[CTL_ID_IFACE..CTL_ID_IFACE + 4].copy_from_slice(&CTL_IFACE_MIXER.to_le_bytes());
        ioctl(self.file.as_raw_fd(), SNDRV_CTL_IOCTL_ELEM_READ, &mut value)?;
        Ok(value)
    }

    fn read_info(&self, ctl: &MixerControl, item: Option<u32>) -> io::Result<[u8; CTL_INFO_SIZE]> {
        let mut info = [0u8; CTL_INFO_SIZE];
        info[CTL_ID_NUMID..CTL_ID_NUMID + 4].copy_from_slice(&ctl.numid.to_le_bytes());
        info[CTL_ID_IFACE..CTL_ID_IFACE + 4].copy_from_slice(&CTL_IFACE_MIXER.to_le_bytes());
        if let Some(i) = item {
            info[CTL_INFO_ITEM..CTL_INFO_ITEM + 4].copy_from_slice(&i.to_le_bytes());
        }
        ioctl(self.file.as_raw_fd(), SNDRV_CTL_IOCTL_ELEM_INFO, &mut info)?;
        Ok(info)
    }

    /// Item names of an enumerated control (in index order).
    pub fn enum_items_ctl(&self, ctl: &MixerControl) -> io::Result<Vec<String>> {
        let info = self.read_info(ctl, None)?;
        let items = rd_u32(&info, CTL_INFO_ITEMS);
        if items > 256 {
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                "too many enum items",
            ));
        }
        let mut out = Vec::with_capacity(items as usize);
        for i in 0..items {
            let info = self.read_info(ctl, Some(i))?;
            out.push(cstr(
                &info[CTL_INFO_ENUM_NAME..CTL_INFO_ENUM_NAME + CTL_INFO_ENUM_NAME_LEN],
            ));
        }
        Ok(out)
    }

    pub fn enum_items(&self, name: &str) -> io::Result<Vec<String>> {
        let ctl = self.find(name)?;
        self.enum_items_ctl(&ctl)
    }

    /// Sets an enumerated control by its item name (e.g. "AIF1_PB", "On").
    pub fn set_enum_ctl(&self, ctl: &MixerControl, tag: &str) -> io::Result<()> {
        let items = self.enum_items_ctl(ctl)?;
        let idx = items
            .iter()
            .position(|s| s == tag)
            .or_else(|| items.iter().position(|s| s.eq_ignore_ascii_case(tag)))
            .ok_or_else(|| {
                io::Error::new(
                    io::ErrorKind::InvalidInput,
                    format!("{}: no enum item {tag} in {:?}", ctl.name, items),
                )
            })?;
        let mut value = self.read_value(ctl.numid)?;
        value[CTL_VALUE_INT0..CTL_VALUE_INT0 + 4].copy_from_slice(&(idx as u32).to_le_bytes());
        ioctl(
            self.file.as_raw_fd(),
            SNDRV_CTL_IOCTL_ELEM_WRITE,
            &mut value,
        )?;
        Ok(())
    }

    pub fn set_enum(&self, name: &str, tag: &str) -> io::Result<()> {
        let ctl = self.find(name)?;
        self.set_enum_ctl(&ctl, tag)
    }

    fn value_stride(ctl: &MixerControl) -> usize {
        if ctl.type_ == CTL_TYPE_ENUMERATED {
            4
        } else {
            std::mem::size_of::<libc::c_long>()
        }
    }

    pub fn get_ctl(&self, ctl: &MixerControl) -> io::Result<Vec<i32>> {
        let value = self.read_value(ctl.numid)?;
        let stride = Self::value_stride(ctl);
        Ok((0..ctl.count as usize)
            .map(|i| {
                let off = CTL_VALUE_INT0 + i * stride;
                if stride == 4 {
                    rd_i32(&value, off)
                } else {
                    let v = i64::from_le_bytes(value[off..off + 8].try_into().unwrap());
                    v as i32
                }
            })
            .collect())
    }

    pub fn set_ctl(&self, ctl: &MixerControl, values: &[i32]) -> io::Result<()> {
        let mut value = self.read_value(ctl.numid)?;
        let stride = Self::value_stride(ctl);
        for (i, v) in values.iter().enumerate().take(ctl.count as usize) {
            let off = CTL_VALUE_INT0 + i * stride;
            if stride == 4 {
                value[off..off + 4].copy_from_slice(&v.to_le_bytes());
            } else {
                value[off..off + 8].copy_from_slice(&(*v as i64).to_le_bytes());
            }
        }
        ioctl(
            self.file.as_raw_fd(),
            SNDRV_CTL_IOCTL_ELEM_WRITE,
            &mut value,
        )?;
        Ok(())
    }

    pub fn get(&self, name: &str) -> io::Result<Vec<i32>> {
        let ctl = self.find(name)?;
        self.get_ctl(&ctl)
    }

    pub fn set(&self, name: &str, values: &[i32]) -> io::Result<()> {
        let ctl = self.find(name)?;
        self.set_ctl(&ctl, values)
    }
}

/* ---------- system audio routes (speaker TAS2563 / mic WCD937x) ---------- */

/// True once the sm6150 sound card has registered with ALSA.
pub fn sound_card_present() -> bool {
    std::fs::read_to_string("/proc/asound/cards")
        .map(|s| s.to_lowercase().contains("sm6150"))
        .unwrap_or(false)
}

pub fn wait_sound_card(timeout_secs: u64) -> bool {
    let deadline = std::time::Instant::now() + std::time::Duration::from_secs(timeout_secs);
    loop {
        if sound_card_present() {
            return true;
        }
        if std::time::Instant::now() >= deadline {
            return false;
        }
        std::thread::sleep(std::time::Duration::from_millis(500));
    }
}

fn apply_int(m: &Mixer, name: &str, values: &[i32], warnings: &mut Vec<String>) -> bool {
    match m.find(name).and_then(|c| m.set_ctl(&c, values)) {
        Ok(()) => true,
        Err(e) => {
            warnings.push(format!("{name}: {e}"));
            false
        }
    }
}

fn apply_enum(m: &Mixer, name: &str, tag: &str, warnings: &mut Vec<String>) -> bool {
    match m.find(name).and_then(|c| m.set_enum_ctl(&c, tag)) {
        Ok(()) => true,
        Err(e) => {
            warnings.push(format!("{name}: {e}"));
            false
        }
    }
}

fn apply_switch(m: &Mixer, name: &str, on: bool, warnings: &mut Vec<String>) -> bool {
    match m.find(name) {
        Ok(ctl) if ctl.type_ == CTL_TYPE_ENUMERATED => {
            let tag = if on { "On" } else { "Off" };
            match m.set_enum_ctl(&ctl, tag) {
                Ok(()) => true,
                Err(_) => match m.set_ctl(&ctl, &[on as i32]) {
                    Ok(()) => true,
                    Err(e) => {
                        warnings.push(format!("{name}: {e}"));
                        false
                    }
                },
            }
        }
        Ok(ctl) => match m.set_ctl(&ctl, &[on as i32]) {
            Ok(()) => true,
            Err(e) => {
                warnings.push(format!("{name}: {e}"));
                false
            }
        },
        Err(e) => {
            warnings.push(format!("{name}: {e}"));
            false
        }
    }
}

/// Headphone/base playback path (legacy `/usr/bin/audio-route`): WCD937x RX
/// DMA + HPH/macro route plus the PRI_MI2S path used by the TAS2563 amp.
pub fn route_headphone(m: &Mixer) -> Vec<String> {
    let mut w = Vec::new();
    apply_int(
        m,
        "RX_CDC_DMA_RX_0 Audio Mixer MultiMedia1",
        &[1, 1],
        &mut w,
    );
    apply_int(m, "PRI_MI2S_RX Audio Mixer MultiMedia1", &[1, 1], &mut w);
    apply_enum(m, "RX_MACRO RX0 MUX", "AIF1_PB", &mut w);
    apply_enum(m, "RX_MACRO RX1 MUX", "AIF1_PB", &mut w);
    apply_enum(m, "RX_CDC_DMA_RX_0 Channels", "Two", &mut w);
    apply_enum(m, "RX INT0_1 MIX1 INP0", "RX0", &mut w);
    apply_enum(m, "RX INT1_1 MIX1 INP0", "RX1", &mut w);
    apply_enum(m, "RX INT0 DEM MUX", "CLSH_DSM_OUT", &mut w);
    apply_enum(m, "RX INT1 DEM MUX", "CLSH_DSM_OUT", &mut w);
    apply_switch(m, "RX_COMP1 Switch", false, &mut w);
    apply_switch(m, "RX_COMP2 Switch", false, &mut w);
    apply_switch(m, "HPHL_COMP Switch", true, &mut w);
    apply_switch(m, "HPHR_COMP Switch", true, &mut w);
    apply_switch(m, "HPHL_RDAC Switch", true, &mut w);
    apply_switch(m, "HPHR_RDAC Switch", true, &mut w);
    apply_int(m, "HPHL Volume", &[16], &mut w);
    apply_int(m, "HPHR Volume", &[16], &mut w);
    w
}

/// TAS2563 loudspeaker on PRI_MI2S (legacy `nova-audio-route speaker`).
pub fn route_speaker(m: &Mixer, level: i32) -> Vec<String> {
    let mut w = Vec::new();
    apply_int(m, "PRI_MI2S_RX Audio Mixer MultiMedia1", &[1, 1], &mut w);
    apply_enum(m, "PRIM_MI2S_RX Channels", "One", &mut w);
    apply_enum(m, "PRIM_MI2S_RX SampleRate", "KHZ_48", &mut w);
    apply_enum(m, "PRIM_MI2S_RX Format", "S16_LE", &mut w);
    apply_int(m, "Configuration", &[0], &mut w);
    apply_int(m, "Amp Output Level", &[level.clamp(0, 22)], &mut w);
    w
}

/// WCD937x AMIC1 capture path (legacy `nova-audio-route mic`).
pub fn route_mic(m: &Mixer, adc_gain: i32, dec_gain: i32) -> Vec<String> {
    let mut w = Vec::new();
    apply_enum(m, "TX DEC0 MUX", "SWR_MIC", &mut w);
    apply_enum(m, "TX SMIC MUX0", "ADC0", &mut w);
    apply_switch(m, "ADC1_MIXER Switch", true, &mut w);
    apply_enum(m, "TX_CDC_DMA_TX_3 Channels", "One", &mut w);
    apply_switch(m, "TX_AIF1_CAP Mixer DEC0", true, &mut w);
    apply_switch(m, "MultiMedia1 Mixer TX_CDC_DMA_TX_3", true, &mut w);
    apply_int(m, "ADC1 Volume", &[adc_gain.clamp(0, 20)], &mut w);
    apply_int(m, "TX_DEC0 Volume", &[dec_gain.clamp(0, 124)], &mut w);
    w
}

/// Prints the current voice-related mixer controls (best effort).
pub fn route_status(m: &Mixer) -> Vec<String> {
    let mut out = Vec::new();
    for name in [
        "RX_CDC_DMA_RX_0 Audio Mixer MultiMedia1",
        "PRI_MI2S_RX Audio Mixer MultiMedia1",
        "PRIM_MI2S_RX Channels",
        "Configuration",
        "Amp Output Level",
        "TX DEC0 MUX",
        "TX SMIC MUX0",
        "ADC1_MIXER Switch",
        "TX_CDC_DMA_TX_3 Channels",
        "TX_AIF1_CAP Mixer DEC0",
        "MultiMedia1 Mixer TX_CDC_DMA_TX_3",
        "ADC1 Volume",
        "TX_DEC0 Volume",
        "HPHL_RDAC Switch",
    ] {
        match m.find(name) {
            Ok(ctl) => match m.get_ctl(&ctl) {
                Ok(vals) => out.push(format!("{name} = {vals:?}")),
                Err(e) => out.push(format!("{name}: {e}")),
            },
            Err(_) => {}
        }
    }
    out
}

/* ---------- WAV ---------- */

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Wav {
    pub rate: u32,
    pub channels: u16,
    pub bits: u16,
    pub data: Vec<u8>,
}

impl Wav {
    pub fn parse(buf: &[u8]) -> Result<Wav, String> {
        if buf.len() < 44 || &buf[0..4] != b"RIFF" || &buf[8..12] != b"WAVE" {
            return Err("not a RIFF/WAVE file".into());
        }
        let mut pos = 12;
        let mut rate = 0;
        let mut channels = 0;
        let mut bits = 0;
        let mut fmt = 0;
        let mut data = None;
        while pos + 8 <= buf.len() {
            let id = &buf[pos..pos + 4];
            let size = u32::from_le_bytes(buf[pos + 4..pos + 8].try_into().unwrap()) as usize;
            let body = buf
                .get(pos + 8..pos + 8 + size)
                .ok_or("truncated WAV chunk")?;
            if id == b"fmt " && body.len() >= 16 {
                fmt = u16::from_le_bytes([body[0], body[1]]) as u32;
                channels = u16::from_le_bytes([body[2], body[3]]);
                rate = u32::from_le_bytes([body[4], body[5], body[6], body[7]]);
                bits = u16::from_le_bytes([body[14], body[15]]);
            } else if id == b"data" {
                data = Some(body.to_vec());
            }
            pos += 8 + size + (size & 1);
        }
        if fmt != 1 {
            return Err("only PCM WAV is supported".into());
        }
        let data = data.ok_or("WAV has no data chunk")?;
        if channels == 0 || rate == 0 || bits != 16 {
            return Err("only 16-bit PCM with channels/rate is supported".into());
        }
        Ok(Wav {
            rate,
            channels,
            bits,
            data,
        })
    }

    pub fn to_bytes(&self) -> Vec<u8> {
        let mut out = Vec::new();
        let data_len = self.data.len() as u32;
        out.extend_from_slice(b"RIFF");
        out.extend_from_slice(&(36 + data_len).to_le_bytes());
        out.extend_from_slice(b"WAVEfmt ");
        out.extend_from_slice(&16u32.to_le_bytes());
        out.extend_from_slice(&1u16.to_le_bytes()); // PCM
        out.extend_from_slice(&self.channels.to_le_bytes());
        out.extend_from_slice(&self.rate.to_le_bytes());
        let byte_rate = self.rate * self.channels as u32 * (self.bits as u32 / 8);
        out.extend_from_slice(&byte_rate.to_le_bytes());
        let block = self.channels * (self.bits / 8);
        out.extend_from_slice(&block.to_le_bytes());
        out.extend_from_slice(&self.bits.to_le_bytes());
        out.extend_from_slice(b"data");
        out.extend_from_slice(&data_len.to_le_bytes());
        out.extend_from_slice(&self.data);
        out
    }
}

/// Stereo 16-bit sine wave of `ms` milliseconds.
pub fn tone(rate: u32, hz: u32, ms: u32) -> Vec<u8> {
    let frames = (rate as u64 * ms as u64 / 1000) as usize;
    let mut out = Vec::with_capacity(frames * 4);
    for n in 0..frames {
        let phase = (n as f64 * hz as f64 / rate as f64 * std::f64::consts::TAU).sin();
        let sample = (phase * 8000.0) as i16;
        out.extend_from_slice(&sample.to_le_bytes());
        out.extend_from_slice(&sample.to_le_bytes());
    }
    out
}

pub fn play_wav(path: &str) -> io::Result<()> {
    let raw = std::fs::read(path)?;
    let wav = Wav::parse(&raw).map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e))?;
    play_pcm(&wav.data, wav.rate, wav.channels as u32)
}

pub fn play_pcm(data: &[u8], rate: u32, channels: u32) -> io::Result<()> {
    let mut pcm = Pcm::open_playback()?;
    pcm.set_params(rate, channels)?;
    pcm.prepare()?;
    let chunk = pcm.period_frames * 2 * channels as usize;
    let mut off = 0;
    while off < data.len() {
        let end = (off + chunk).min(data.len());
        let mut part = data[off..end].to_vec();
        pcm.write_frames(&mut part)?;
        off = end;
    }
    pcm.drain()
}

pub fn record_wav(path: &str, seconds: u32) -> io::Result<()> {
    let mut pcm = Pcm::open_capture()?;
    pcm.set_params(48_000, 2)?;
    pcm.prepare()?;
    let chunk = pcm.period_frames * 4;
    let total = 48_000usize * seconds as usize;
    let mut data = Vec::with_capacity(total * 4);
    while data.len() / 4 < total {
        let mut buf = vec![0u8; chunk];
        let n = pcm.read_frames(&mut buf)?;
        if n == 0 {
            break;
        }
        data.extend_from_slice(&buf[..n * 4]);
    }
    let wav = Wav {
        rate: 48_000,
        channels: 2,
        bits: 16,
        data,
    };
    std::fs::write(path, wav.to_bytes())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn uapi_constants_match_asound_h() {
        assert_eq!(SNDRV_PCM_IOCTL_HW_PARAMS, 0xc260_4111);
        assert_eq!(SNDRV_PCM_IOCTL_HW_REFINE, 0xc260_4110);
        assert_eq!(SNDRV_PCM_IOCTL_WRITEI_FRAMES, 0x4018_4150);
        assert_eq!(SNDRV_PCM_IOCTL_READI_FRAMES, 0x8018_4151);
        assert_eq!(SNDRV_CTL_IOCTL_ELEM_LIST, 0xc050_5510);
        assert_eq!(SNDRV_CTL_IOCTL_ELEM_INFO, 0xc110_5511);
        assert_eq!(SNDRV_CTL_IOCTL_ELEM_READ, 0xc4c8_5512);
        assert_eq!(SNDRV_CTL_IOCTL_ELEM_WRITE, 0xc4c8_5513);
        assert_eq!(std::mem::size_of::<Xferi>(), 24);
        assert_eq!(std::mem::offset_of!(Xferi, result), 0);
        assert_eq!(std::mem::offset_of!(Xferi, buf), 8);
        assert_eq!(std::mem::offset_of!(Xferi, frames), 16);
    }

    #[test]
    fn parses_mixer_info() {
        let mut id = [0u8; CTL_ID_SIZE];
        id[CTL_ID_NUMID..CTL_ID_NUMID + 4].copy_from_slice(&7u32.to_le_bytes());
        id[CTL_ID_IFACE..CTL_ID_IFACE + 4].copy_from_slice(&CTL_IFACE_MIXER.to_le_bytes());
        for (i, b) in b"Master".iter().enumerate() {
            id[CTL_ID_NAME + i] = *b;
        }
        let mut info = [0u8; CTL_INFO_SIZE];
        info[CTL_INFO_TYPE..CTL_INFO_TYPE + 4].copy_from_slice(&CTL_TYPE_INTEGER.to_le_bytes());
        info[CTL_INFO_COUNT..CTL_INFO_COUNT + 4].copy_from_slice(&2u32.to_le_bytes());
        info[CTL_INFO_MIN..CTL_INFO_MIN + 4].copy_from_slice(&0i32.to_le_bytes());
        info[CTL_INFO_MAX..CTL_INFO_MAX + 4].copy_from_slice(&100i32.to_le_bytes());
        assert_eq!(
            parse_info(&id, &info),
            MixerControl {
                numid: 7,
                name: "Master".into(),
                type_: CTL_TYPE_INTEGER,
                count: 2,
                min: 0,
                max: 100
            }
        );
    }

    #[test]
    fn mixer_missing_device_is_a_clean_error() {
        assert!(Mixer::open("/dev/definitely-not-ctl").is_err());
    }

    #[test]
    fn ctl_enum_and_value_offsets_match_asound_h() {
        assert_eq!(CTL_VALUE_INT0, 72);
        assert_eq!(CTL_INFO_TYPE, 64);
        assert_eq!(CTL_INFO_COUNT, 72);
        assert_eq!(CTL_INFO_ITEMS, 80);
        assert_eq!(CTL_INFO_ITEM, 84);
        assert_eq!(CTL_INFO_ENUM_NAME, 88);
        assert_eq!(CTL_INFO_ENUM_NAME_LEN, 64);
        let int_ctl = MixerControl {
            numid: 1,
            name: "Master".into(),
            type_: CTL_TYPE_INTEGER,
            count: 2,
            min: 0,
            max: 100,
        };
        let enum_ctl = MixerControl {
            type_: CTL_TYPE_ENUMERATED,
            ..int_ctl.clone()
        };
        assert_eq!(
            Mixer::value_stride(&int_ctl),
            std::mem::size_of::<libc::c_long>()
        );
        assert_eq!(Mixer::value_stride(&enum_ctl), 4);
    }

    #[test]
    fn param_offsets_match_asound_h() {
        let mut hw = [0u8; HW_SIZE];
        set_interval(&mut hw, PARAM_RATE, 48_000);
        assert_eq!(interval_offset(PARAM_RATE), 260 + 3 * 12);
        assert_eq!(interval_min(&hw, PARAM_RATE), 48_000);
        set_mask(&mut hw, 1, 1 << FORMAT_S16_LE);
        assert_eq!(mask(&hw, 1), 1 << FORMAT_S16_LE);
        assert_eq!(mask(&hw, 0), 0);
    }

    #[test]
    fn wav_roundtrip() {
        let wav = Wav {
            rate: 44_100,
            channels: 2,
            bits: 16,
            data: vec![1, 2, 3, 4, 5, 6],
        };
        let bytes = wav.to_bytes();
        assert_eq!(Wav::parse(&bytes).unwrap(), wav);
        assert!(Wav::parse(b"RIFFxxxxWAVE").is_err());
        assert!(Wav::parse(&bytes[..20]).is_err());
    }

    #[test]
    fn tone_shape() {
        let t = tone(48_000, 440, 1000);
        assert_eq!(t.len(), 48_000 * 4);
        let samples: Vec<i16> = t
            .chunks_exact(2)
            .map(|c| i16::from_le_bytes([c[0], c[1]]))
            .collect();
        assert_eq!(samples[0], 0);
        assert!(samples.iter().any(|s| *s > 7000));
        assert!(samples.iter().any(|s| *s < -7000));
        assert_eq!(tone(48_000, 440, 0).len(), 0);
    }

    #[test]
    fn missing_device_is_a_clean_error() {
        assert!(Pcm::open("/dev/definitely-not-snd").is_err());
    }
}
