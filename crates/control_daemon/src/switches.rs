//! Multi-position switches driven by one button each (mapping.toml `[[switches]]`).
//!
//! * `cycle`: every press moves to the next position, wrapping after the last one.
//! * `momentary`: two positions, the second one only while the button is held.
//!
//! A switch can have a failsafe position. While its condition holds the failsafe position is
//! sent, presses are ignored, and the switch resumes from the failsafe position afterwards:
//!
//! * `disarmed` (default): not armed, menu open, or the gamepad lost.
//! * `device_lost`: only the gamepad lost.
//!
//! With the menu open presses are always ignored and momentary switches read as released.
//! Pure: no I/O.

use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Copy, Default, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum SwitchKind {
    #[default]
    Cycle,
    Momentary,
}

#[derive(Debug, Clone, Copy, Default, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum FailsafeWhen {
    #[default]
    Disarmed,
    DeviceLost,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct SwitchPosition {
    /// Shown in the UI; an empty label shows nothing for this position
    #[serde(default)]
    pub label: String,
    pub us: u16,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct SwitchConfig {
    pub name: String,
    /// CRSF channel, 6-15 (0-3 are the sticks, 4 is AUX1, 5 is turbo)
    pub channel: usize,
    /// Key name (`BTN_TL2`) or hat direction (`ABS_HAT0Y-`)
    pub button: String,
    #[serde(default)]
    pub kind: SwitchKind,
    pub positions: Vec<SwitchPosition>,
    /// Position at startup (until a failsafe condition first applies)
    #[serde(default)]
    pub initial: usize,
    /// Position forced while `failsafe_when` holds; none = the switch is never forced
    #[serde(default)]
    pub failsafe: Option<usize>,
    #[serde(default)]
    pub failsafe_when: FailsafeWhen,
}

impl SwitchConfig {
    pub fn validate(&self) -> anyhow::Result<()> {
        let name = &self.name;
        anyhow::ensure!(!name.is_empty(), "switch without a name");
        anyhow::ensure!(
            (6..16).contains(&self.channel),
            "switch {name}: channel {} is not 6-15",
            self.channel
        );
        match self.kind {
            SwitchKind::Cycle => anyhow::ensure!(
                (2..=8).contains(&self.positions.len()),
                "switch {name}: a cycle switch needs 2-8 positions"
            ),
            SwitchKind::Momentary => anyhow::ensure!(
                self.positions.len() == 2,
                "switch {name}: a momentary switch needs exactly 2 positions (released, held)"
            ),
        }
        for p in &self.positions {
            anyhow::ensure!((1000..=2000).contains(&p.us), "switch {name}: us {} is not 1000-2000", p.us);
        }
        anyhow::ensure!(self.initial < self.positions.len(), "switch {name}: initial out of range");
        if let Some(f) = self.failsafe {
            anyhow::ensure!(f < self.positions.len(), "switch {name}: failsafe out of range");
        }
        Ok(())
    }
}

/// What the switches need from the rest of the tick
#[derive(Debug, Clone, Copy, Default)]
pub struct SwitchContext {
    pub armed: bool,
    pub menu_open: bool,
    pub device_present: bool,
}

/// One switch's input this tick
#[derive(Debug, Clone, Copy, Default)]
pub struct SwitchInput {
    pub presses: u32,
    pub held: bool,
}

#[derive(Debug, Clone, Serialize, PartialEq)]
pub struct SwitchView {
    pub name: String,
    pub channel: usize,
    pub position: usize,
    pub label: String,
    pub value_us: u16,
    /// The failsafe position is being forced
    pub forced: bool,
    /// "cycle" or "momentary" (mapping.toml `kind`)
    pub kind: &'static str,
}

#[derive(Debug, Clone)]
pub struct Switches {
    configs: Vec<SwitchConfig>,
    positions: Vec<usize>,
    forced: Vec<bool>,
}

impl Switches {
    pub fn new(configs: Vec<SwitchConfig>) -> Self {
        let positions = configs.iter().map(|c| c.initial).collect();
        let forced = vec![false; configs.len()];
        Self { configs, positions, forced }
    }

    pub fn len(&self) -> usize {
        self.configs.len()
    }

    pub fn is_empty(&self) -> bool {
        self.configs.is_empty()
    }

    /// `inputs` is in configuration order
    pub fn update(&mut self, inputs: &[SwitchInput], ctx: SwitchContext) {
        for (i, config) in self.configs.iter().enumerate() {
            let input = inputs.get(i).copied().unwrap_or_default();
            let condition = match config.failsafe_when {
                FailsafeWhen::Disarmed => !ctx.armed || ctx.menu_open || !ctx.device_present,
                FailsafeWhen::DeviceLost => !ctx.device_present,
            };
            if let (Some(failsafe), true) = (config.failsafe, condition) {
                self.positions[i] = failsafe;
                self.forced[i] = true;
                continue;
            }
            self.forced[i] = false;
            let usable = ctx.device_present && !ctx.menu_open;
            match config.kind {
                SwitchKind::Cycle => {
                    if usable && input.presses > 0 {
                        let n = config.positions.len();
                        self.positions[i] = (self.positions[i] + input.presses as usize) % n;
                    }
                }
                SwitchKind::Momentary => self.positions[i] = usize::from(usable && input.held),
            }
        }
    }

    /// (channel, µs) of every switch
    pub fn channels(&self) -> impl Iterator<Item = (usize, u16)> + '_ {
        self.configs.iter().zip(&self.positions).map(|(c, &p)| (c.channel, c.positions[p].us))
    }

    pub fn views(&self) -> Vec<SwitchView> {
        self.configs
            .iter()
            .enumerate()
            .map(|(i, c)| {
                let p = self.positions[i];
                SwitchView {
                    name: c.name.clone(),
                    channel: c.channel,
                    position: p,
                    label: c.positions[p].label.clone(),
                    value_us: c.positions[p].us,
                    forced: self.forced[i],
                    kind: match c.kind {
                        SwitchKind::Cycle => "cycle",
                        SwitchKind::Momentary => "momentary",
                    },
                }
            })
            .collect()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn pos(label: &str, us: u16) -> SwitchPosition {
        SwitchPosition { label: label.into(), us }
    }

    fn mode() -> SwitchConfig {
        SwitchConfig {
            name: "mode".into(),
            channel: 8,
            button: "BTN_TL2".into(),
            kind: SwitchKind::Cycle,
            positions: vec![pos("Teleop", 1000), pos("Assisted", 1500), pos("Auto", 2000)],
            initial: 0,
            failsafe: Some(0),
            failsafe_when: FailsafeWhen::Disarmed,
        }
    }

    const ARMED: SwitchContext = SwitchContext { armed: true, menu_open: false, device_present: true };
    const DISARMED: SwitchContext = SwitchContext { armed: false, menu_open: false, device_present: true };

    fn press(s: &mut Switches, ctx: SwitchContext) -> u16 {
        s.update(&[SwitchInput { presses: 1, held: false }], ctx);
        s.channels().next().unwrap().1
    }

    #[test]
    fn cycle_wraps_through_positions() {
        let mut s = Switches::new(vec![mode()]);
        assert_eq!(press(&mut s, ARMED), 1500);
        assert_eq!(press(&mut s, ARMED), 2000);
        assert_eq!(press(&mut s, ARMED), 1000);
        // Two presses within one tick are two steps
        s.update(&[SwitchInput { presses: 2, held: false }], ARMED);
        assert_eq!(s.views()[0].label, "Auto");
    }

    #[test]
    fn failsafe_while_disarmed_ignores_presses_and_resumes_from_failsafe() {
        let mut s = Switches::new(vec![mode()]);
        assert_eq!(press(&mut s, ARMED), 1500);
        assert_eq!(press(&mut s, DISARMED), 1000, "disarm forces the failsafe position");
        assert!(s.views()[0].forced);
        assert_eq!(press(&mut s, DISARMED), 1000, "presses ignored while forced");
        s.update(&[SwitchInput::default()], ARMED);
        assert_eq!(s.views()[0].position, 0, "re-armed: starts again from the failsafe position");
        assert!(!s.views()[0].forced);
        let menu = SwitchContext { menu_open: true, ..ARMED };
        assert_eq!(press(&mut s, menu), 1000);
        let lost = SwitchContext { device_present: false, ..ARMED };
        assert_eq!(press(&mut s, lost), 1000);
    }

    #[test]
    fn failsafe_on_device_lost_only() {
        let mut s = Switches::new(vec![SwitchConfig { failsafe_when: FailsafeWhen::DeviceLost, ..mode() }]);
        assert_eq!(press(&mut s, DISARMED), 1500, "selectable while disarmed");
        let menu = SwitchContext { menu_open: true, ..DISARMED };
        assert_eq!(press(&mut s, menu), 1500, "menu open: presses ignored, position kept");
        let lost = SwitchContext { device_present: false, ..DISARMED };
        assert_eq!(press(&mut s, lost), 1000);
    }

    #[test]
    fn no_failsafe_keeps_position() {
        let mut s = Switches::new(vec![SwitchConfig { failsafe: None, initial: 2, ..mode() }]);
        assert_eq!(press(&mut s, DISARMED), 1000);
        let lost = SwitchContext { device_present: false, ..ARMED };
        assert_eq!(press(&mut s, lost), 1000, "gamepad lost: no presses, position kept");
        assert!(!s.views()[0].forced);
    }

    #[test]
    fn momentary_follows_the_button() {
        let config = SwitchConfig {
            name: "home".into(),
            channel: 6,
            kind: SwitchKind::Momentary,
            positions: vec![pos("", 1000), pos("Return home", 2000)],
            ..mode()
        };
        let mut s = Switches::new(vec![config]);
        let held = [SwitchInput { presses: 0, held: true }];
        s.update(&held, ARMED);
        assert_eq!(s.channels().next(), Some((6, 2000)));
        s.update(&[SwitchInput::default()], ARMED);
        assert_eq!(s.channels().next(), Some((6, 1000)));
        s.update(&held, DISARMED);
        assert_eq!(s.channels().next(), Some((6, 1000)), "failsafe while disarmed");
        s.update(&held, SwitchContext { menu_open: true, ..ARMED });
        assert_eq!(s.channels().next(), Some((6, 1000)));
    }

    #[test]
    fn validation() {
        assert!(mode().validate().is_ok());
        assert!(SwitchConfig { channel: 5, ..mode() }.validate().is_err(), "turbo channel");
        assert!(SwitchConfig { channel: 4, ..mode() }.validate().is_err(), "AUX1");
        assert!(SwitchConfig { channel: 16, ..mode() }.validate().is_err());
        assert!(SwitchConfig { positions: vec![pos("a", 1000)], ..mode() }.validate().is_err());
        assert!(SwitchConfig { positions: vec![pos("a", 900), pos("b", 2000)], ..mode() }.validate().is_err());
        assert!(SwitchConfig { initial: 3, ..mode() }.validate().is_err());
        assert!(SwitchConfig { failsafe: Some(3), ..mode() }.validate().is_err());
        assert!(SwitchConfig { kind: SwitchKind::Momentary, ..mode() }.validate().is_err(), "3 positions");
    }
}
