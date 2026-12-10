mod apps;
mod displays;
mod menu;
mod native_picker;
mod wallet;

use apps::App;
use serde::{Deserialize, Serialize};
use std::ffi::{CStr, CString, OsString};
use std::os::raw::{c_char, c_int};
use std::os::unix::ffi::{OsStrExt, OsStringExt};
use std::{
    env, fs, io,
    panic::{AssertUnwindSafe, catch_unwind},
    path::{Path, PathBuf},
    process::{Command, ExitCode},
    ptr,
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

    fn command_args(&self, launcher: &Path, wallet: Wallet) -> Vec<std::ffi::OsString> {
        let mut args = Vec::new();
        match self {
            Self::Routed { assignments } => {
                if assignments.len() > 1 {
                    args.push(OsString::from("--refill"));
                    args.push(launcher.as_os_str().to_owned());
                    args.push(OsString::from("--app-keys"));
                    args.push(OsString::from(
                        assignments
                            .iter()
                            .map(|slot| slot.app.selection_key())
                            .collect::<Vec<_>>()
                            .join("\n"),
                    ));
                }
                args.push(OsString::from("--route-apps"));
                args.push(OsString::from("--"));
                for (index, slot) in assignments.iter().enumerate() {
                    if index > 0 {
                        args.push(OsString::from("--next"));
                    }
                    args.push(OsString::from(&slot.output));
                    args.push(OsString::from(if slot.app.terminal {
                        "terminal"
                    } else {
                        "gui"
                    }));
                    args.extend(
                        slot.app
                            .launch_argv(wallet)
                            .into_iter()
                            .map(std::ffi::OsString::from),
                    );
                }
            }
            Self::Pair { left, right } => {
                if let Some(right) = right {
                    args.push(OsString::from("--refill"));
                    args.push(launcher.as_os_str().to_owned());
                    args.push(OsString::from("--app-keys"));
                    args.push(OsString::from(
                        [left.selection_key(), right.selection_key()].join("\n"),
                    ));
                }
                let terminals = match (left.terminal, right.as_ref().is_some_and(|a| a.terminal)) {
                    (true, true) => "both",
                    (true, false) => "left",
                    (false, true) => "right",
                    _ => "none",
                };
                args.push(OsString::from("--terminals"));
                args.push(OsString::from(terminals));
                args.push(OsString::from("--"));
                args.extend(
                    left.launch_argv(wallet)
                        .into_iter()
                        .map(std::ffi::OsString::from),
                );
                if let Some(right) = right {
                    args.push(OsString::from("--next"));
                    args.extend(
                        right
                            .launch_argv(wallet)
                            .into_iter()
                            .map(std::ffi::OsString::from),
                    );
                }
            }
        }
        args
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
                if assignments.len() > 1 {
                    command.arg("--refill").arg(picker_path_for(cage));
                    command.arg("--app-keys").arg(
                        assignments
                            .iter()
                            .map(|slot| slot.app.selection_key())
                            .collect::<Vec<_>>()
                            .join("\n"),
                    );
                }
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
                if let Some(right) = right {
                    command.arg("--refill").arg(picker_path_for(cage));
                    command
                        .arg("--app-keys")
                        .arg([left.selection_key(), right.selection_key()].join("\n"));
                }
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

fn picker_path_for(_cage: &Path) -> PathBuf {
    PathBuf::from("internal")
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
    let mut args = env::args_os().skip(1);
    let first = args.next().ok_or("missing Cage binary path")?;
    let entries = apps::discover();
    let path = state_path()?;
    let mut saved = match fs::read(&path) {
        Ok(bytes) => serde_json::from_slice(&bytes)?,
        Err(e) if e.kind() == io::ErrorKind::NotFound => Saved::default(),
        Err(e) => return Err(e.into()),
    };
    let cage = PathBuf::from(first);
    let mut ui = menu::Menu::new(displays::Displays::load()?);
    loop {
        match ui.pick(&entries, &mut saved, &path, &cage)? {
            menu::Action::Quit => return Ok(()),
            menu::Action::Start(launch) => match launch.start(&cage, saved.wallet) {
                Ok(true) => {
                    saved.recent = Some(launch);
                    persist(&path, &saved)?;
                    ui.session_finished();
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

pub fn run_standalone() -> ExitCode {
    match run() {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("cage-launcher: {e}");
            ExitCode::FAILURE
        }
    }
}

pub struct CageLaunchPlan {
    args: Vec<CString>,
    launch: Launch,
    state_path: PathBuf,
    use_kmscon: bool,
}

fn load_saved(path: &Path) -> io::Result<Saved> {
    match fs::read(path) {
        Ok(bytes) => serde_json::from_slice(&bytes).map_err(io::Error::other),
        Err(error) if error.kind() == io::ErrorKind::NotFound => Ok(Saved::default()),
        Err(error) => Err(error),
    }
}

fn run_menu_once(cage: &Path, launcher: &Path) -> Result<Option<CageLaunchPlan>, String> {
    let entries = apps::discover();
    let path = state_path().map_err(|error| error.to_string())?;
    let mut saved = load_saved(&path).map_err(|error| error.to_string())?;
    let mut ui = menu::Menu::new(displays::Displays::load().map_err(|error| error.to_string())?);
    match ui
        .pick(&entries, &mut saved, &path, cage)
        .map_err(|error| error.to_string())?
    {
        menu::Action::Quit => Ok(None),
        menu::Action::Start(launch) => {
            saved
                .wallet
                .prepare()
                .map_err(|error| format!("{} 不可用：{error}", saved.wallet.label()))?;
            let args = launch
                .command_args(launcher, saved.wallet)
                .into_iter()
                .map(|arg| {
                    CString::new(arg.as_os_str().as_bytes())
                        .map_err(|_| "参数包含 NUL 字节".to_owned())
                })
                .collect::<Result<Vec<_>, _>>()?;
            Ok(Some(CageLaunchPlan {
                args,
                launch,
                state_path: path,
                use_kmscon: in_kmscon(),
            }))
        }
    }
}

unsafe fn write_error(error_out: *mut *mut c_char, message: String) {
    if !error_out.is_null() {
        let safe = message.replace('\0', "�");
        let value = CString::new(safe).unwrap_or_else(|_| CString::new("launcher error").unwrap());
        unsafe { *error_out = value.into_raw() };
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn cage_launcher_run(
    cage_path: *const c_char,
    launcher_path: *const c_char,
    out_plan: *mut *mut CageLaunchPlan,
    error_out: *mut *mut c_char,
) -> c_int {
    if out_plan.is_null() {
        return -1;
    }
    unsafe { *out_plan = ptr::null_mut() };
    if !error_out.is_null() {
        unsafe { *error_out = ptr::null_mut() };
    }
    let result = catch_unwind(AssertUnwindSafe(|| {
        if cage_path.is_null() || launcher_path.is_null() {
            return Err("missing Cage or launcher path".to_owned());
        }
        let cage = PathBuf::from(OsString::from_vec(
            unsafe { CStr::from_ptr(cage_path) }.to_bytes().to_vec(),
        ));
        let launcher = PathBuf::from(OsString::from_vec(
            unsafe { CStr::from_ptr(launcher_path) }.to_bytes().to_vec(),
        ));
        run_menu_once(&cage, &launcher)
    }));
    match result {
        Ok(Ok(Some(plan))) => {
            unsafe { *out_plan = Box::into_raw(Box::new(plan)) };
            0
        }
        Ok(Ok(None)) => 1,
        Ok(Err(error)) => {
            unsafe { write_error(error_out, error) };
            -1
        }
        Err(_) => {
            unsafe { write_error(error_out, "panic in Rust launcher".to_owned()) };
            -1
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn cage_launcher_plan_argc(plan: *const CageLaunchPlan) -> usize {
    if plan.is_null() {
        return 0;
    }
    unsafe { (*plan).args.len() }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn cage_launcher_plan_arg(
    plan: *const CageLaunchPlan,
    index: usize,
) -> *const c_char {
    if plan.is_null() {
        return ptr::null();
    }
    unsafe {
        (&(*plan).args)
            .get(index)
            .map_or(ptr::null(), |arg| arg.as_ptr())
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn cage_launcher_plan_uses_kmscon(plan: *const CageLaunchPlan) -> bool {
    !plan.is_null() && unsafe { (*plan).use_kmscon }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn cage_launcher_plan_complete(
    plan: *const CageLaunchPlan,
    success: bool,
) -> c_int {
    if plan.is_null() || !success {
        return 0;
    }
    let plan = unsafe { &*plan };
    let mut saved = match load_saved(&plan.state_path) {
        Ok(saved) => saved,
        Err(_) => return -1,
    };
    saved.recent = Some(plan.launch.clone());
    persist(&plan.state_path, &saved).map_or(-1, |_| 0)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn cage_launcher_plan_destroy(plan: *mut CageLaunchPlan) {
    if !plan.is_null() {
        drop(unsafe { Box::from_raw(plan) });
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn cage_launcher_error_destroy(error: *mut c_char) {
    if !error.is_null() {
        drop(unsafe { CString::from_raw(error) });
    }
}
