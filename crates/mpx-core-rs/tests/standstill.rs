//! Plays every case of `spec/conformance/standstill.vectors.json`.
use mpx_core_rs::{Standstill, SyncplayMachine, standstill};
use mpx_protocol::DriftConfig;
use serde::Deserialize;
use std::collections::BTreeMap;

type TestResult = Result<(), Box<dyn std::error::Error>>;

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Spec {
    times: Times,
    standstill_vectors: Vec<Case>,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Times {
    stands_ms: u64,
    moved_ms: u64,
}
#[derive(Deserialize)]
struct Case {
    id: String,
    steps: Vec<Step>,
}
#[derive(Deserialize)]
#[serde(
    tag = "kind",
    rename_all = "camelCase",
    rename_all_fields = "camelCase"
)]
enum Step {
    Room {
        now_ms: u64,
        paused: bool,
        position_ms: u64,
    },
    Seats {
        now_ms: u64,
        ready: BTreeMap<String, Option<bool>>,
    },
    Back {
        now_ms: u64,
        goes_back_to_ms: Option<u64>,
    },
}

#[test]
fn every_standstill_case_passes() -> TestResult {
    let raw = include_str!("../../../spec/conformance/standstill.vectors.json");
    let spec: Spec = serde_json::from_str(raw)?;
    assert_eq!(
        (spec.times.stands_ms, spec.times.moved_ms),
        (standstill::STANDS_MS, standstill::MOVED_MS)
    );
    assert!(!spec.standstill_vectors.is_empty());
    for Case { id, steps } in spec.standstill_vectors {
        let room = |paused, position_ms, now_ms| {
            SyncplayMachine::new(
                "alice",
                0,
                paused,
                position_ms,
                now_ms,
                DriftConfig::default(),
            )
        };
        let mut state = room(true, 0, 0);
        let mut seats = vec![];
        let mut now = Standstill::default();
        for step in steps {
            let at = match step {
                Step::Room {
                    now_ms,
                    paused,
                    position_ms,
                } => {
                    state = room(paused, position_ms, now_ms);
                    now_ms
                }
                Step::Seats { now_ms, ready } => {
                    seats = ready.into_values().collect();
                    now_ms
                }
                Step::Back {
                    now_ms,
                    goes_back_to_ms,
                } => {
                    assert_eq!(now.goes_back_to(now_ms), goes_back_to_ms, "{id}");
                    continue;
                }
            };
            now = now.next(seats.iter().copied(), &state, at);
        }
    }
    Ok(())
}
