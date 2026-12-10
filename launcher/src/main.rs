mod apps;
mod displays;
mod menu;
mod wallet;

use apps::App;
use serde::{Deserialize, Serialize};
use std::{
    env, fs, io,
    path::{Path, PathBuf},
    process::{Command, ExitCode},
};
use wallet::Wallet;

#[derive(Clone, Deserialize, Serialize)]
struct Assignment {
    output: String,
    app: App,
}

#[derive(Clone, Deserialize, Serialize)]
#[serde(untagged)]
enum Launch {
    Routed { assignments: Vec<Assignment> },
    Pair { left: App, right: Option<App> },
}

impl Launch {
    fn pair(left: App, right: Option<App>) -> Self {
        Self::Pair { left, right }
    }

    fn descriptions(&self) -> Vec<String> {
        match self {
            Self::Routed { assignments } => assignments
                .iter()
                .map(|slot| format!("{} → {}", slot.output, slot.app.name))
                .collect(),
            Self::Pair {
                left,
                right: Some(right),
            } => vec![
                format!("左 → {}", left.name),
                format!("右 → {}", right.name),
            ],
            Self::Pair { left, right: None } => vec![left.name.clone()],
        }
    }

    fn label(&self) -> String {
        self.descriptions().join("  │  ")
    }

    fn start(&self, cage: &Path, wallet: Wallet) -> io::Result<bool> {
        wallet
            .prepare()
            .map_err(|error| io::Error::other(format!("{} 不可用：{error}", wallet.label())))?;
        let mut command = if in_kmscon() {
            let mut command = Command::new("kmscon-launch-gui");
            command.arg(cage);
            command
        } else {
            Command::new(cage)
        };
        match self {
            Self::Routed { assignments } => {
                command.args(["--route-apps", "--"]);
                for (index, slot) in assignments.iter().enumerate() {
                    if index > 0 {
                        command.arg("--next");
                    }
                    command.args([
                        slot.output.as_str(),
                        if slot.app.terminal { "terminal" } else { "gui" },
                    ]);
                    slot.app.append_args(&mut command, wallet);
                }
            }
            Self::Pair { left, right } => {
                let terminals = match (left.terminal, right.as_ref().is_some_and(|a| a.terminal)) {
                    (true, true) => "both",
                    (true, false) => "left",
                    (false, true) => "right",
                    _ => "none",
                };
                command.args(["--terminals", terminals, "--"]);
                left.append_args(&mut command, wallet);
                if let Some(right) = right {
                    command.arg("--next");
                    right.append_args(&mut command, wallet);
                }
            }
        }
        command.status().map(|status| status.success())
    }
}

#[derive(Deserialize, Serialize)]
struct Preset {
    name: String,
    launch: Launch,
}

#[derive(Default, Deserialize, Serialize)]
struct Saved {
    presets: Vec<Preset>,
    recent: Option<Launch>,
    #[serde(default)]
    wallet: Wallet,
}

fn state_path() -> io::Result<PathBuf> {
    let root = env::var_os("XDG_STATE_HOME")
        .map(PathBuf::from)
        .filter(|p| p.is_absolute())
        .or_else(|| env::var_os("HOME").map(|home| PathBuf::from(home).join(".local/state")))
        .ok_or_else(|| io::Error::other("HOME is not set"))?;
    Ok(root.join("cage").join("launcher.json"))
}

fn persist(path: &Path, saved: &Saved) -> io::Result<()> {
    fs::create_dir_all(path.parent().unwrap())?;
    let staging = path.with_extension(format!("{}.tmp", std::process::id()));
    fs::write(&staging, serde_json::to_vec_pretty(saved)?)?;
    fs::rename(staging, path)
}

fn in_kmscon() -> bool {
    if let Some(value) = env::var_os("CAGE_KMSCON") {
        return value == "1";
    }
    if env::var("TERM").is_ok_and(|term| term.starts_with("kmscon")) {
        return true;
    }
    let mut pid = std::process::id();
    while pid > 1 {
        let Ok(status) = fs::read_to_string(format!("/proc/{pid}/status")) else {
            break;
        };
        if status.lines().any(|line| {
            line.strip_prefix("Name:")
                .is_some_and(|v| v.trim().starts_with("kmscon"))
        }) {
            return true;
        }
        let Some(parent) = status
            .lines()
            .find_map(|line| line.strip_prefix("PPid:")?.trim().parse::<u32>().ok())
        else {
            break;
        };
        if parent == pid {
            break;
        }
        pid = parent;
    }
    false
}

fn run() -> Result<(), Box<dyn std::error::Error>> {
    let cage = env::args_os()
        .nth(1)
        .map(PathBuf::from)
        .ok_or("missing Cage binary path")?;
    let entries = apps::discover();
    let path = state_path()?;
    let mut saved = match fs::read(&path) {
        Ok(bytes) => serde_json::from_slice(&bytes)?,
        Err(e) if e.kind() == io::ErrorKind::NotFound => Saved::default(),
        Err(e) => return Err(e.into()),
    };
    let mut ui = menu::Menu::new(displays::Displays::load()?);
    loop {
        match ui.pick(&entries, &mut saved, &path, &cage)? {
            menu::Action::Quit => return Ok(()),
            menu::Action::Start(launch) => match launch.start(&cage, saved.wallet) {
                Ok(true) => {
                    saved.recent = Some(launch);
                    persist(&path, &saved)?;
                    return Ok(());
                }
                Ok(false) => {
                    eprintln!("Cage did not complete; press Enter to return to the launcher.");
                    let _ = io::stdin().read_line(&mut String::new());
                }
                Err(e) => {
                    eprintln!("Cannot start Cage: {e}. Press Enter to return to the launcher.");
                    let _ = io::stdin().read_line(&mut String::new());
                }
            },
        }
    }
}

fn main() -> ExitCode {
    match run() {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("cage-launcher: {e}");
            ExitCode::FAILURE
        }
    }
}
