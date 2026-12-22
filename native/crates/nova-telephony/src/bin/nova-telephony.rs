//! `nova-telephony` - QMI skeleton for SIM/network status on the Nova modem.
//!
//!   nova-telephony status     discover services and query SIM/network/IMEI
//!
//! Runs on the phone (QRTR services from the ONLINE modem) and safely on any
//! host: a missing service is reported, never a panic.

use std::time::{Duration, Instant};

use nova_telephony::qmi::{self, Response, Tlv};
use nova_telephony::qrtr::Qrtr;
use nova_telephony::services::{
    parse_card_status, parse_imei, parse_serving_system, DMS, DMS_GET_IDS, NAS,
    NAS_GET_SERVING_SYSTEM, UIM, UIM_GET_CARD_STATUS,
};

fn query(
    q: &Qrtr,
    service: u32,
    msg_id: u16,
    txn: u16,
    params: &[Tlv],
) -> Result<Response, String> {
    let (node, port) = q
        .lookup(service, 1)
        .map_err(|e| e.to_string())?
        .ok_or_else(|| format!("service {service:#04x} không có"))?;
    let msg = qmi::encode_request(txn, msg_id, params);
    q.send_to(node, port, &msg).map_err(|e| e.to_string())?;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        if let Some((data, n, p)) = q.recv(300).map_err(|e| e.to_string())? {
            if n != node || p != port {
                continue;
            }
            if let Some(r) = qmi::decode_response(&data) {
                if r.txn == txn {
                    return Ok(r);
                }
            }
        }
    }
    Err("timeout".into())
}

fn dump(r: &Response) {
    println!("  result={} error={} tlvs={}", r.result, r.error, r.tlvs.len());
    for t in &r.tlvs {
        let hex: String = t
            .value
            .iter()
            .take(32)
            .map(|b| format!("{b:02x}"))
            .collect();
        println!(
            "    tlv 0x{:02x} len={} {}{}",
            t.kind,
            t.value.len(),
            hex,
            if t.value.len() > 32 { "..." } else { "" }
        );
    }
}

fn main() {
    let _ = std::env::args().skip(1).collect::<Vec<_>>();
    let q = match Qrtr::open() {
        Ok(q) => q,
        Err(e) => {
            eprintln!("nova-telephony: QRTR không khả dụng: {e}");
            std::process::exit(1);
        }
    };
    println!("=== Nova telephony (QMI skeleton) ===");
    for (name, svc) in [("DMS", DMS), ("NAS", NAS), ("UIM", UIM), ("LOC", 0x10)] {
        match q.lookup(svc, 1) {
            Ok(Some((node, port))) => println!("{name:>3}: node={node} port={port}"),
            Ok(None) => println!("{name:>3}: không tìm thấy"),
            Err(e) => println!("{name:>3}: {e}"),
        }
    }

    println!("--- UIM: trạng thái SIM ---");
    match query(&q, UIM, UIM_GET_CARD_STATUS, 1, &[]) {
        Ok(r) => {
            dump(&r);
            match parse_card_status(&r) {
                Some(c) => println!(
                    "  => {} (upin={} retries={} puk={})",
                    c.label(),
                    c.upin_state,
                    c.upin_retries,
                    c.puk_retries
                ),
                None => println!("  => không có TLV card status"),
            }
        }
        Err(e) => println!("  lỗi: {e}"),
    }

    println!("--- NAS: mạng đang phục vụ ---");
    match query(&q, NAS, NAS_GET_SERVING_SYSTEM, 2, &[]) {
        Ok(r) => {
            dump(&r);
            if let Some(s) = parse_serving_system(&r) {
                println!(
                    "  => {} · operator {} · radio_if={} cs={} ps={}",
                    s.registration_label(),
                    s.operator(),
                    s.radio_if,
                    s.cs_attach,
                    s.ps_attach
                );
            }
        }
        Err(e) => println!("  lỗi: {e}"),
    }

    println!("--- DMS: IMEI ---");
    match query(&q, DMS, DMS_GET_IDS, 3, &[]) {
        Ok(r) => {
            dump(&r);
            if let Some(imei) = parse_imei(&r) {
                println!("  IMEI={imei}");
            }
        }
        Err(e) => println!("  lỗi: {e}"),
    }
}
