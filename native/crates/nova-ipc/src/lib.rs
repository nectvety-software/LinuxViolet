//! Wire format shared by `nova-init`, `nova-serviced` and the CLI.
//!
//! One frame is `kind: u16 | length: u32 | payload[length]` in little
//! endian. Payloads are UTF-8 text for phase B; binary payloads stay
//! possible because the length is explicit. Decoding never panics on a
//! truncated buffer: it returns `None` and the caller keeps the remainder.

pub const MAX_FRAME: usize = 64 * 1024;
pub const HEADER: usize = 6;

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Message {
    /// Free-form log line (service output, init notices).
    Log(String),
    /// Service state change: service name + state word.
    ServiceState { name: String, state: String },
    /// Request to stop the whole userspace.
    Shutdown,
    /// Control request from the CLI to nova-serviced.
    Command(String),
    /// Control answer from nova-serviced.
    Reply(String),
}

impl Message {
    fn kind(&self) -> u16 {
        match self {
            Message::Log(_) => 1,
            Message::ServiceState { .. } => 2,
            Message::Shutdown => 3,
            Message::Command(_) => 4,
            Message::Reply(_) => 5,
        }
    }

    fn payload(&self) -> Vec<u8> {
        match self {
            Message::Log(s) => s.as_bytes().to_vec(),
            Message::ServiceState { name, state } => {
                format!("{name}\n{state}").into_bytes()
            }
            Message::Shutdown => Vec::new(),
            Message::Command(s) | Message::Reply(s) => s.as_bytes().to_vec(),
        }
    }

    pub fn from_parts(kind: u16, payload: &[u8]) -> Option<Message> {
        match kind {
            1 => Some(Message::Log(String::from_utf8(payload.to_vec()).ok()?)),
            2 => {
                let text = String::from_utf8(payload.to_vec()).ok()?;
                let (name, state) = text.split_once('\n')?;
                Some(Message::ServiceState {
                    name: name.to_string(),
                    state: state.to_string(),
                })
            }
            3 => Some(Message::Shutdown),
            4 => Some(Message::Command(
                String::from_utf8(payload.to_vec()).ok()?,
            )),
            5 => Some(Message::Reply(String::from_utf8(payload.to_vec()).ok()?)),
            _ => None,
        }
    }

    pub fn encode(&self, out: &mut Vec<u8>) {
        let payload = self.payload();
        out.extend_from_slice(&self.kind().to_le_bytes());
        out.extend_from_slice(&(payload.len() as u32).to_le_bytes());
        out.extend_from_slice(&payload);
    }

    /// Tries to decode one frame from the front of `buf`.
    pub fn decode(buf: &[u8]) -> Option<(Message, usize)> {
        if buf.len() < HEADER {
            return None;
        }
        let kind = u16::from_le_bytes([buf[0], buf[1]]);
        let len = u32::from_le_bytes([buf[2], buf[3], buf[4], buf[5]]) as usize;
        if len > MAX_FRAME || buf.len() < HEADER + len {
            return None;
        }
        let msg = Message::from_parts(kind, &buf[HEADER..HEADER + len])?;
        Some((msg, HEADER + len))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn roundtrip(msg: Message) {
        let mut buf = Vec::new();
        msg.encode(&mut buf);
        let (got, used) = Message::decode(&buf).unwrap();
        assert_eq!(got, msg);
        assert_eq!(used, buf.len());
    }

    #[test]
    fn roundtrips_every_message() {
        roundtrip(Message::Log("nova-shell started".into()));
        roundtrip(Message::ServiceState {
            name: "nova-shell".into(),
            state: "running".into(),
        });
        roundtrip(Message::Shutdown);
        roundtrip(Message::Command("start nova-shell".into()));
        roundtrip(Message::Reply("ok".into()));
    }

    #[test]
    fn truncated_and_unknown_frames_are_rejected() {
        let mut buf = Vec::new();
        Message::Log("hello".into()).encode(&mut buf);
        assert!(Message::decode(&buf[..3]).is_none());
        assert!(Message::decode(&buf[..buf.len() - 1]).is_none());
        let mut bad = Vec::new();
        bad.extend_from_slice(&99u16.to_le_bytes());
        bad.extend_from_slice(&0u32.to_le_bytes());
        assert!(Message::decode(&bad).is_none());
    }

    #[test]
    fn one_frame_then_remainder() {
        let mut buf = Vec::new();
        Message::Log("a".into()).encode(&mut buf);
        Message::Shutdown.encode(&mut buf);
        let (first, used) = Message::decode(&buf).unwrap();
        assert_eq!(first, Message::Log("a".into()));
        let (second, _) = Message::decode(&buf[used..]).unwrap();
        assert_eq!(second, Message::Shutdown);
    }
}
