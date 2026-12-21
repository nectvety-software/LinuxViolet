//! QMI services and the SIM/network status parsers.
//!
//! Message ids follow the public QMI service specifications; parsers are
//! best-effort and the CLI dumps raw TLVs so the layouts can be confirmed
//! against the real modem (drv-telephony in tools/drives-rs carries the same
//! service ids: NAS 0x03, DMS 0x02, UIM 0x0b).

use crate::qmi::{self, Response};

pub const DMS: u32 = 0x02;
pub const NAS: u32 = 0x03;
pub const UIM: u32 = 0x0B;

pub const DMS_GET_IDS: u16 = 0x0025;
pub const UIM_GET_CARD_STATUS: u16 = 0x002F;
pub const NAS_GET_SERVING_SYSTEM: u16 = 0x0024;

/* TLV ids used below */
pub const TLV_SERVING_SYSTEM: u8 = 0x01;
pub const TLV_CURRENT_PLMN: u8 = 0x12;
pub const TLV_CARD_STATUS: u8 = 0x10;
pub const TLV_IMEI: u8 = 0x11;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct CardStatus {
    /// 0 = absent, 1 = present, 2 = error, 3 = ... (QMI UIM spec)
    pub card_state: u8,
    pub upin_state: u8,
    pub upin_retries: u8,
    pub puk_retries: u8,
}

impl CardStatus {
    pub fn label(&self) -> &'static str {
        match self.card_state {
            0 => "Không có SIM",
            1 => "Có SIM",
            2 => "SIM lỗi",
            _ => "Không rõ",
        }
    }

    pub fn needs_pin(&self) -> bool {
        matches!(self.upin_state, 1..=7)
    }
}

pub fn parse_card_status(r: &Response) -> Option<CardStatus> {
    let v = r.tlv(TLV_CARD_STATUS)?;
    Some(CardStatus {
        card_state: qmi::u8_at(v, 0)?,
        upin_state: qmi::u8_at(v, 1).unwrap_or(0),
        upin_retries: qmi::u8_at(v, 2).unwrap_or(0),
        puk_retries: qmi::u8_at(v, 3).unwrap_or(0),
    })
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct ServingSystem {
    pub registration_state: u8,
    pub cs_attach: u8,
    pub ps_attach: u8,
    pub radio_if: u8,
    pub mcc: u16,
    pub mnc: u16,
}

impl ServingSystem {
    pub fn registration_label(&self) -> &'static str {
        match self.registration_state {
            0 => "Chưa đăng ký",
            1 => "Đã đăng ký (home)",
            2 => "Đang tìm mạng",
            3 => "Bị từ chối",
            4 => "Không rõ",
            5 => "Đã đăng ký (roaming)",
            _ => "Không rõ",
        }
    }

    pub fn operator(&self) -> String {
        format!("{:03}-{:03}", self.mcc, self.mnc)
    }
}

pub fn parse_serving_system(r: &Response) -> Option<ServingSystem> {
    let v = r.tlv(TLV_SERVING_SYSTEM)?;
    let mut s = ServingSystem {
        registration_state: qmi::u8_at(v, 0)?,
        cs_attach: qmi::u8_at(v, 1).unwrap_or(0),
        ps_attach: qmi::u8_at(v, 2).unwrap_or(0),
        // byte 3 = selected network, byte 4 = radio_if count, 5.. = radio_if
        radio_if: qmi::u8_at(v, 5).unwrap_or(0),
        ..Default::default()
    };
    if let Some(plmn) = r.tlv(TLV_CURRENT_PLMN) {
        if let Some((mcc, mnc)) = qmi::decode_plmn(plmn) {
            s.mcc = mcc;
            s.mnc = mnc;
        }
    }
    Some(s)
}

pub fn parse_imei(r: &Response) -> Option<String> {
    let v = r.tlv(TLV_IMEI)?;
    let mut out = String::new();
    for b in v {
        if *b == 0 {
            break;
        }
        out.push(*b as char);
    }
    (!out.is_empty()).then_some(out)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::qmi::Tlv;

    fn response(msg_id: u16, tlvs: Vec<Tlv>) -> Response {
        Response { txn: 1, msg_id, result: 0, error: 0, tlvs }
    }

    #[test]
    fn card_status_parsing() {
        let r = response(UIM_GET_CARD_STATUS, vec![Tlv::new(0x10, vec![1, 2, 3, 4])]);
        let c = parse_card_status(&r).unwrap();
        assert_eq!(c.card_state, 1);
        assert_eq!(c.label(), "Có SIM");
        assert!(c.needs_pin());
        let absent = response(UIM_GET_CARD_STATUS, vec![Tlv::new(0x10, vec![0, 0, 0, 0])]);
        assert_eq!(parse_card_status(&absent).unwrap().label(), "Không có SIM");
        assert!(!parse_card_status(&absent).unwrap().needs_pin());
        assert!(parse_card_status(&response(1, vec![])).is_none());
    }

    #[test]
    fn serving_system_parsing() {
        // reg=1, cs=1, ps=2, selected=0, radio_if_count=1, radio_if=6 (LTE)
        let mut serving = vec![1u8, 1, 2, 0, 1, 6];
        serving.push(0);
        let r = response(
            NAS_GET_SERVING_SYSTEM,
            vec![
                Tlv::new(TLV_SERVING_SYSTEM, serving),
                Tlv::new(TLV_CURRENT_PLMN, vec![0x54, 0x02, 0xF1]),
            ],
        );
        let s = parse_serving_system(&r).unwrap();
        assert_eq!(s.registration_state, 1);
        assert_eq!(s.radio_if, 6);
        assert_eq!(s.mcc, 452);
        assert_eq!(s.mnc, 1);
        assert_eq!(s.operator(), "452-001");
        assert_eq!(s.registration_label(), "Đã đăng ký (home)");
        assert!(parse_serving_system(&response(1, vec![])).is_none());
    }

    #[test]
    fn imei_parsing() {
        let mut v = b"123456789012345".to_vec();
        v.push(0);
        let r = response(DMS_GET_IDS, vec![Tlv::new(TLV_IMEI, v)]);
        assert_eq!(parse_imei(&r).unwrap(), "123456789012345");
        assert!(parse_imei(&response(DMS_GET_IDS, vec![])).is_none());
    }
}
