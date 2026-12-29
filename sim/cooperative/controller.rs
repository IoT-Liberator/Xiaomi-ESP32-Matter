//! A packed controller in CortexSim. The host build of the ESP32 MIIO
//! driver receives complete lines, paced by the controller's virtual clock.
#[path = "../tests/harness/mod.rs"]
mod harness;
#[allow(dead_code)]
#[path = "../tests/harness/particle_uart.rs"]
mod particle_uart;

use cortexsim_core::chip::{Model, STM32F412RE};
use harness::unit::{both, MiioLink, Slot, Transfer, Unit};
use particle_uart::{checksum, measurement, Peer};
use std::io::{self, BufRead, Write};

fn boot() -> Unit {
    let mut unit = Unit::silent(Default::default());
    let sensor = both!(unit, b => Peer::replace(&mut b.devices, &b.pms, &[]));
    let frame = match unit.id {
        "mb3" => measurement(0x43, 0x80, 12),
        "vb4" => {
            let mut frame = measurement(0x44, 0x82, 20);
            frame[8..10].copy_from_slice(&80u16.to_be_bytes());
            frame[10..12].copy_from_slice(&8u16.to_be_bytes());
            frame[29] = 1;
            checksum(&mut frame);
            frame
        }
        _ => unreachable!(),
    };
    for second in 1..=120 {
        sensor.send(second * 1_000_000_000_000, &frame);
    }
    emit(&unit, "boot");
    unit
}

fn emit(unit: &Unit, body: impl std::fmt::Display) {
    println!("{} {body}", unit.now_ms());
    io::stdout().flush().unwrap();
}

// Same delivery mechanism as CortexSim's MiioHost. A paused clock lets the
// external client spend arbitrary wall time deciding what to send.
fn deliver(unit: &mut Unit, bytes: Vec<u8>) {
    if bytes.is_empty() {
        return;
    }
    let (chip, uart) = match &unit.board {
        Slot(_) => (&STM32F412RE, 1),
        Transfer(sim) => (sim.b.product.chip, sim.b.product.miio),
    };
    let address = chip
        .periphs
        .iter()
        .find(|p| matches!(p.model, Model::UsartV1 {index} if index as usize == uart))
        .unwrap()
        .base;
    both!(unit, b => {
        let sys = &b.mcu.sys;
        sys.p.f4.uart_rx.borrow_mut()[uart].extend(bytes);
        sys.p.rx_byte(sys, address, 0);
    });
}

// Stop the stock peer from replying. Feed every complete UART line through
// the ESP32 host build, including identity, polls, reports and SET results.
fn radio(unit: &mut Unit, duration: u64, commands: &mut impl Iterator<Item = io::Result<String>>) {
    unit.host().silent = true;
    let mut cursor = unit.host().lines.len();
    let end = unit.now_ms() + duration;
    while unit.now_ms() < end {
        unit.run(20.min(end - unit.now_ms()));
        while let Some((_, line)) = unit.host().lines.get(cursor).cloned() {
            cursor += 1;
            emit(unit, format!("rx {line}"));
            let reply = commands.next().unwrap().unwrap();
            if !reply.is_empty() {
                deliver(unit, format!("{reply}\r").into_bytes());
            }
        }
    }
    unit.host().silent = false;
}

fn main() {
    let mut unit = boot();
    let mut commands = io::stdin().lock().lines();
    while let Some(Ok(line)) = commands.next() {
        let reply = match line.as_str() {
            "local" => {
                let (s, p) = unit.ids().pm25;
                unit.get(s, p)
            }
            "disconnect" => {
                unit.host().silent = true;
                unit.run(4200);
                unit.host().silent = false;
                "ok".into()
            }
            "compare" => {
                radio(&mut unit, 450, &mut commands);
                assert!(unit.panel_lit());
                let reference = harness::golden("binding_compare_pm25").1;
                assert!(
                    unit.frame() == reference,
                    "comparison page differs from OLED reference"
                );
                "ok".into()
            }
            _ if line.starts_with("run ") => {
                radio(&mut unit, line[4..].parse().unwrap(), &mut commands);
                "ok".into()
            }
            // Independent observer reads the controller between interactions.
            "word 11" => unit.get(91, 11),
            "word 15" => unit.get(91, 15),
            "read 55" | "read 56" | "read 58" => {
                unit.ask(&format!("down air_get 91 {}", &line[5..]))
            }
            _ if line.starts_with("coarse ") => {
                let selector = &line[7..];
                assert_eq!(selector.len(), 22);
                assert!(selector.bytes().all(|c| c.is_ascii_hexdigit()));
                unit.ask(&format!(r#"down air_set 91 53 "{selector}""#))
            }
            _ => panic!("unknown simulator command"),
        };
        emit(&unit, reply);
    }
    assert_eq!(unit.resets(), 0);
    let local = unit.ids().pm25;
    for (id, value) in harness::miio::reported_properties(&unit.host().lines) {
        assert!(!matches!(id, (91, 50..=59)));
        if id == local {
            assert_ne!(value, "34", "recirculated the peer maximum");
        }
    }
}
