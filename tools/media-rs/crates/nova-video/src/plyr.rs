//! `plyr` - Rust port of Plyrio.
//!
//! Original: <https://github.com/zainulhassan815/plyrio> (GPL-3.0), an MIT App
//! Inventor 2 extension that embeds the Plyr.io video player in a WebView and
//! drives it from Java blocks. The WebView, `Plyr.js`, the JS bridge and the
//! Android fullscreen chrome cannot exist on QEAF, so this port keeps the
//! player model the blocks expose:
//!
//! - media types (`video`, `audio`, `hls`, `vimeo`, `youtube`);
//! - the twelve UI controls as a bitmask;
//! - subtitle tracks (`add_subtitle`, `remove_subtitles`, `current_track`);
//! - quality selection (`set_quality`, 1-based like the original);
//! - transport (`play`, `pause`, `stop`, `seek_to`, `forward`, `rewind`,
//!   `set_loop`, `set_speed_milli`);
//! - visibility toggles (`controls_visible`, `captions_visible`);
//! - the event set (`Ready`, `Play`, `Pause`, `Complete`, `FullScreenChanged`,
//!   `GotMetadata`, `TimeUpdated`, `GotText`, `TrackAdded`, `LoadingState`,
//!   `Error`) as a polled queue;
//! - `format` milliseconds to `hh:mm:ss`.
//!
//! Decoding/rendering is the app's job (for example the QEAF media library);
//! this library is the state machine between input and a media sink.

#![allow(dead_code)]

pub const MAX_TRACKS: usize = 8;
pub const MAX_QUALITIES: usize = 8;
pub const MAX_EVENTS: usize = 24;
pub const MAX_TEXT: usize = 96;
pub const MAX_SOURCE: usize = 160;

// ---------------------------------------------------------------- text

/// Fixed-capacity UTF-8 string.
#[derive(Clone, Copy)]
pub struct Text {
    bytes: [u8; MAX_TEXT],
    len: u8,
}

impl Text {
    pub const fn new() -> Self {
        Self { bytes: [0; MAX_TEXT], len: 0 }
    }

    pub fn from(value: &str) -> Self {
        let mut text = Self::new();
        let max = value.len().min(MAX_TEXT - 1);
        text.bytes[..max].copy_from_slice(&value.as_bytes()[..max]);
        text.len = max as u8;
        text
    }

    pub fn as_str(&self) -> &str {
        core::str::from_utf8(&self.bytes[..self.len as usize]).unwrap_or("")
    }

    pub fn is_empty(&self) -> bool {
        self.len == 0
    }
}

impl Default for Text {
    fn default() -> Self {
        Self::new()
    }
}

impl PartialEq for Text {
    fn eq(&self, other: &Self) -> bool {
        self.as_str() == other.as_str()
    }
}
impl Eq for Text {}

// ---------------------------------------------------------------- enums

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum MediaType {
    Video,
    Audio,
    Hls,
    Vimeo,
    YouTube,
}

impl MediaType {
    pub fn name(self) -> &'static str {
        match self {
            MediaType::Video => "video",
            MediaType::Audio => "audio",
            MediaType::Hls => "hls",
            MediaType::Vimeo => "vimeo",
            MediaType::YouTube => "youtube",
        }
    }

    pub fn from_name(name: &str) -> Option<Self> {
        for kind in [MediaType::Video, MediaType::Audio, MediaType::Hls,
                     MediaType::Vimeo, MediaType::YouTube] {
            if name.eq_ignore_ascii_case(kind.name()) {
                return Some(kind);
            }
        }
        None
    }
}

/// The twelve controls the original exposes as `Controls*` properties.
#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Control {
    PlayLarge = 0,
    Play,
    Rewind,
    Forward,
    Progress,
    CurrentTime,
    Duration,
    Mute,
    Volume,
    Captions,
    Settings,
    FullScreen,
}

pub const CONTROLS: [Control; 12] = [
    Control::PlayLarge, Control::Play, Control::Rewind, Control::Forward,
    Control::Progress, Control::CurrentTime, Control::Duration,
    Control::Mute, Control::Volume, Control::Captions, Control::Settings,
    Control::FullScreen,
];

impl Control {
    pub fn name(self) -> &'static str {
        match self {
            Control::PlayLarge => "play-large",
            Control::Play => "play",
            Control::Rewind => "rewind",
            Control::Forward => "fast-forward",
            Control::Progress => "progress",
            Control::CurrentTime => "current-time",
            Control::Duration => "duration",
            Control::Mute => "mute",
            Control::Volume => "volume",
            Control::Captions => "captions",
            Control::Settings => "settings",
            Control::FullScreen => "fullscreen",
        }
    }

    pub fn bit(self) -> u16 {
        1u16 << (self as u16)
    }

    pub fn from_name(name: &str) -> Option<Control> {
        for control in CONTROLS {
            if name.eq_ignore_ascii_case(control.name()) {
                return Some(control);
            }
        }
        None
    }
}

/// Bitmask with every control enabled (the default).
pub const ALL_CONTROLS: u16 = (1u16 << CONTROLS.len()) - 1;

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum State {
    Idle,
    Loading,
    Ready,
    Playing,
    Paused,
    Ended,
    Error,
}

// ---------------------------------------------------------------- data

#[derive(Clone, Copy)]
pub struct Track {
    pub path: Text,
    pub language: Text,
    pub label: Text,
}

/// Metadata snapshot delivered by `GotMetadata`.
#[derive(Clone, Copy, PartialEq, Eq)]
pub struct Meta {
    pub source: Text,
    pub media_type: MediaType,
    pub quality: i16,
    pub track_count: u8,
    pub position_ms: u32,
    pub duration_ms: u32,
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Event {
    Error(Text),
    Ready,
    Play,
    Pause,
    Complete,
    FullScreenChanged(bool),
    GotMetadata(Meta),
    TimeUpdated(Text),
    GotText(Text),
    TrackAdded(Text, Text),
    LoadingState(bool),
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Error {
    EmptyMediaType,
    EmptyPath,
    InvalidQuality,
    InvalidTrack,
    NoSpace,
    NotInitialized,
}

// ---------------------------------------------------------------- player

pub struct Player {
    source: Text,
    poster: Text,
    media_type: MediaType,
    controls: u16,
    subtitle: Text,
    subtitle_language: Text,
    subtitle_label: Text,
    tracks: [Track; MAX_TRACKS],
    track_count: usize,
    current_track: i16,
    qualities: [Text; MAX_QUALITIES],
    quality_count: usize,
    current_quality: i16,
    state: State,
    position_ms: u32,
    duration_ms: u32,
    volume: u8,
    muted: bool,
    speed_milli: i32,
    looping: bool,
    controls_visible: bool,
    captions_visible: bool,
    fullscreen: bool,
    initialized: bool,
    events: [Option<Event>; MAX_EVENTS],
    head: usize,
    tail: usize,
}

impl Player {
    pub fn new() -> Self {
        Self {
            source: Text::new(),
            poster: Text::new(),
            media_type: MediaType::Video,
            controls: ALL_CONTROLS,
            subtitle: Text::new(),
            subtitle_language: Text::new(),
            subtitle_label: Text::new(),
            tracks: [Track {
                path: Text::new(),
                language: Text::new(),
                label: Text::new(),
            }; MAX_TRACKS],
            track_count: 0,
            current_track: -1,
            qualities: [Text::new(); MAX_QUALITIES],
            quality_count: 0,
            current_quality: -1,
            state: State::Idle,
            position_ms: 0,
            duration_ms: 0,
            volume: 100,
            muted: false,
            speed_milli: 1000,
            looping: false,
            controls_visible: true,
            captions_visible: false,
            fullscreen: false,
            initialized: false,
            events: [None; MAX_EVENTS],
            head: 0,
            tail: 0,
        }
    }

    // -------------------------------------------------------- lifecycle

    /// The original `Initialize(layout, path, thumbnail, subtitle,
    /// subtitlesLang, mediaType, controls)` without the WebView/layout.
    /// `controls` is a bitmask of [`Control::bit`] values.
    pub fn initialize(&mut self, path: &str, thumbnail: &str, subtitle: &str,
                      subtitle_language: &str, media_type: &str,
                      controls: u16) -> Result<(), Error> {
        let kind = MediaType::from_name(media_type).ok_or(Error::EmptyMediaType)?;
        if path.is_empty() {
            self.push(Event::Error(Text::from("Path can't be empty")));
            return Err(Error::EmptyPath);
        }
        self.source = Text::from(path);
        self.poster = Text::from(thumbnail);
        self.media_type = kind;
        self.controls = controls & ALL_CONTROLS;
        if !subtitle.is_empty() {
            self.subtitle = Text::from(subtitle);
            self.subtitle_language = Text::from(subtitle_language);
            self.subtitle_label = Text::from(if subtitle_language.len() > 2 {
                &subtitle_language[..2]
            } else {
                subtitle_language
            });
        }
        self.initialized = true;
        self.state = State::Loading;
        self.push(Event::LoadingState(true));
        Ok(())
    }

    /// The player page finished loading (the original's `init(...)` call).
    pub fn ready(&mut self) {
        if !self.initialized {
            return;
        }
        self.state = State::Ready;
        self.push(Event::LoadingState(false));
        self.push(Event::Ready);
    }

    // -------------------------------------------------------- getters

    pub fn source(&self) -> &str {
        self.source.as_str()
    }

    pub fn poster(&self) -> &str {
        self.poster.as_str()
    }

    pub fn media_type(&self) -> MediaType {
        self.media_type
    }

    pub fn controls(&self) -> u16 {
        self.controls
    }

    pub fn controls_contains(&self, control: Control) -> bool {
        self.controls & control.bit() != 0
    }

    pub fn track_count(&self) -> usize {
        self.track_count
    }

    pub fn track(&self, index: usize) -> Option<&Track> {
        if index < self.track_count {
            Some(&self.tracks[index])
        } else {
            None
        }
    }

    pub fn current_track(&self) -> i16 {
        self.current_track
    }

    pub fn quality_count(&self) -> usize {
        self.quality_count
    }

    pub fn current_quality(&self) -> i16 {
        self.current_quality
    }

    pub fn state(&self) -> State {
        self.state
    }

    pub fn position_ms(&self) -> u32 {
        self.position_ms
    }

    pub fn duration_ms(&self) -> u32 {
        self.duration_ms
    }

    pub fn volume(&self) -> u8 {
        self.volume
    }

    pub fn muted(&self) -> bool {
        self.muted
    }

    pub fn speed_milli(&self) -> i32 {
        self.speed_milli
    }

    pub fn looping(&self) -> bool {
        self.looping
    }

    pub fn controls_visible(&self) -> bool {
        self.controls_visible
    }

    pub fn captions_visible(&self) -> bool {
        self.captions_visible
    }

    pub fn fullscreen(&self) -> bool {
        self.fullscreen
    }

    // -------------------------------------------------------- transport

    pub fn play(&mut self) {
        if !self.initialized {
            return;
        }
        self.state = State::Playing;
        self.push(Event::Play);
    }

    pub fn pause(&mut self) {
        if self.state == State::Playing {
            self.state = State::Paused;
            self.push(Event::Pause);
        }
    }

    /// Stops and rewinds to the start (the original `player.stop()`).
    pub fn stop(&mut self) {
        self.state = State::Ready;
        self.position_ms = 0;
        self.push(Event::Pause);
        self.push(Event::TimeUpdated(format_time(0)));
    }

    /// `Loop` property: toggles looping.
    pub fn set_loop(&mut self, looping: bool) {
        self.looping = looping;
    }

    /// `SetSource` property.
    pub fn set_source(&mut self, source: &str) -> Result<(), Error> {
        if source.is_empty() {
            self.push(Event::Error(Text::from("Path can't be empty")));
            return Err(Error::EmptyPath);
        }
        self.source = Text::from(source);
        self.position_ms = 0;
        Ok(())
    }

    /// `Thumbnail` property.
    pub fn set_thumbnail(&mut self, poster: &str) {
        self.poster = Text::from(poster);
    }

    /// `AddSubtitle(path, language)`: registers a track and announces it.
    pub fn add_subtitle(&mut self, path: &str, language: &str) -> Result<(), Error> {
        if path.is_empty() {
            self.push(Event::Error(Text::from("Path can't be empty")));
            return Err(Error::EmptyPath);
        }
        if self.track_count >= MAX_TRACKS {
            self.push(Event::Error(Text::from("No space for more subtitle tracks")));
            return Err(Error::NoSpace);
        }
        let label = if language.len() > 2 { &language[..2] } else { language };
        let track = Track {
            path: Text::from(path),
            language: Text::from(language),
            label: Text::from(label),
        };
        self.tracks[self.track_count] = track;
        self.track_count += 1;
        self.current_track = (self.track_count - 1) as i16;
        self.push(Event::TrackAdded(track.language, track.path));
        Ok(())
    }

    /// `RemoveSubtitles`.
    pub fn remove_subtitles(&mut self) {
        self.track_count = 0;
        self.current_track = -1;
        self.captions_visible = false;
    }

    /// `CurrentTrack` property (1-based, 0 disables captions).
    pub fn set_current_track(&mut self, index: i32) -> Result<(), Error> {
        if index == 0 {
            self.current_track = -1;
            return Ok(());
        }
        let zero_based = index - 1;
        if zero_based < 0 || zero_based as usize >= self.track_count {
            self.push(Event::Error(Text::from("Invalid subtitle track index")));
            return Err(Error::InvalidTrack);
        }
        self.current_track = zero_based as i16;
        Ok(())
    }

    /// `SeekTo(milliseconds)`: the original truncates to whole seconds.
    pub fn seek_to(&mut self, milliseconds: u32) {
        self.position_ms = (milliseconds / 1000) * 1000;
        if self.position_ms > self.duration_ms && self.duration_ms > 0 {
            self.position_ms = self.duration_ms;
        }
        self.push(Event::TimeUpdated(format_time(self.position_ms)));
    }

    /// `Forward(milliseconds)`: the original also truncates to seconds.
    pub fn forward(&mut self, milliseconds: u32) {
        self.seek_to(self.position_ms.saturating_add((milliseconds / 1000) * 1000));
    }

    /// `Rewind(milliseconds)`.
    pub fn rewind(&mut self, milliseconds: u32) {
        let step = (milliseconds / 1000) * 1000;
        self.position_ms = self.position_ms.saturating_sub(step);
        self.push(Event::TimeUpdated(format_time(self.position_ms)));
    }

    /// Registers a quality level (the m3u8 levels of the original).
    pub fn add_quality(&mut self, label: &str) -> Result<(), Error> {
        if self.quality_count >= MAX_QUALITIES {
            return Err(Error::NoSpace);
        }
        self.qualities[self.quality_count] = Text::from(label);
        self.quality_count += 1;
        if self.current_quality < 0 {
            self.current_quality = 0;
        }
        Ok(())
    }

    /// `CurrentQuality` property (1-based, like the original's `--index`).
    pub fn set_quality(&mut self, index: i32) -> Result<(), Error> {
        let zero_based = index - 1;
        if zero_based < 0 || zero_based as usize >= self.quality_count {
            self.push(Event::Error(Text::from("Invalid quality index")));
            return Err(Error::InvalidQuality);
        }
        self.current_quality = zero_based as i16;
        Ok(())
    }

    /// `Speed` property in thousandths (1000 = 1x).
    pub fn set_speed_milli(&mut self, speed_milli: i32) {
        if speed_milli > 0 {
            self.speed_milli = speed_milli;
        }
    }

    /// `ControlsVisible(visible)`.
    pub fn set_controls_visible(&mut self, visible: bool) {
        self.controls_visible = visible;
    }

    /// `CaptionsVisible(visible)`.
    pub fn set_captions_visible(&mut self, visible: bool) {
        self.captions_visible = visible;
    }

    /// `GetMetadata`: emits the current metadata snapshot.
    pub fn get_metadata(&mut self) {
        let meta = Meta {
            source: self.source,
            media_type: self.media_type,
            quality: self.current_quality,
            track_count: self.track_count as u8,
            position_ms: self.position_ms,
            duration_ms: self.duration_ms,
        };
        self.push(Event::GotMetadata(meta));
    }

    // ---------------------------------------------- runtime callbacks

    /// The media engine reports the duration once known.
    pub fn set_duration(&mut self, milliseconds: u32) {
        self.duration_ms = milliseconds;
    }

    /// The media engine reports playback progress; emits `TimeUpdated`.
    pub fn update_position(&mut self, milliseconds: u32) {
        self.position_ms = milliseconds;
        self.push(Event::TimeUpdated(format_time(milliseconds)));
    }

    /// The media engine reached the end; loops or emits `Complete`.
    pub fn ended(&mut self) {
        if self.looping {
            self.position_ms = 0;
            self.push(Event::TimeUpdated(format_time(0)));
            self.push(Event::Play);
        } else {
            self.state = State::Ended;
            self.push(Event::Complete);
        }
    }

    /// Caption text for the current time (the JS `gotText` callback).
    pub fn caption_text(&mut self, text: &str) {
        self.push(Event::GotText(Text::from(text)));
    }

    /// Fullscreen changes (the original's web chrome callbacks).
    pub fn set_fullscreen(&mut self, fullscreen: bool) {
        self.fullscreen = fullscreen;
        self.push(Event::FullScreenChanged(fullscreen));
    }

    /// Media engine failure.
    pub fn fail(&mut self, message: &str) {
        self.state = State::Error;
        self.push(Event::Error(Text::from(message)));
    }

    // -------------------------------------------------------- events

    fn push(&mut self, event: Event) {
        let next = (self.head + 1) % MAX_EVENTS;
        if next == self.tail {
            self.tail = (self.tail + 1) % MAX_EVENTS; // drop the oldest
        }
        self.events[self.head] = Some(event);
        self.head = next;
    }

    pub fn next_event(&mut self) -> Option<Event> {
        let event = self.events[self.tail];
        if event.is_some() {
            self.events[self.tail] = None;
            self.tail = (self.tail + 1) % MAX_EVENTS;
        }
        event
    }
}

impl Default for Player {
    fn default() -> Self {
        Self::new()
    }
}

/// Milliseconds to `hh:mm:ss` (the original `Format` block).
pub fn format_time(milliseconds: u32) -> Text {
    let seconds = milliseconds / 1000;
    let hours = seconds / 3600;
    let minutes = (seconds % 3600) / 60;
    let secs = seconds % 60;
    let mut buffer = [0u8; 8];
    buffer[0] = b'0' + (hours / 10) as u8;
    buffer[1] = b'0' + (hours % 10) as u8;
    buffer[2] = b':';
    buffer[3] = b'0' + (minutes / 10) as u8;
    buffer[4] = b'0' + (minutes % 10) as u8;
    buffer[5] = b':';
    buffer[6] = b'0' + (secs / 10) as u8;
    buffer[7] = b'0' + (secs % 10) as u8;
    Text::from(core::str::from_utf8(&buffer).unwrap_or(""))
}
