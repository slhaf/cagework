use gio::{glib, prelude::*};
use serde::{Deserialize, Serialize};

#[derive(Clone, Deserialize, Serialize)]
pub struct App {
    pub name: String,
    pub argv: Vec<String>,
    pub terminal: bool,
    pub cwd: Option<String>,
    #[serde(default)]
    pub desktop_id: Option<String>,
}

pub fn discover() -> Vec<App> {
    let mut apps: Vec<_> = gio::AppInfo::all()
        .into_iter()
        .filter_map(|info| {
            if !info.should_show() {
                return None;
            }
            let desktop = info.downcast::<gio_unix::DesktopAppInfo>().ok()?;
            let name = desktop.display_name().to_string();
            let exec = desktop.string("Exec")?;
            let file = desktop.filename();
            let mut argv = Vec::new();
            for arg in glib::shell_parse_argv(exec.as_str()).ok()? {
                let arg = arg.to_str()?;
                if arg == "%i" {
                    if let Some(icon) = desktop.string("Icon") {
                        argv.extend(["--icon".into(), icon.to_string()]);
                    }
                    continue;
                }
                let mut value = String::new();
                let mut chars = arg.chars();
                while let Some(ch) = chars.next() {
                    if ch != '%' {
                        value.push(ch);
                        continue;
                    }
                    match chars.next()? {
                        '%' => value.push('%'),
                        'c' => value.push_str(&name),
                        'k' => value.push_str(file.as_ref().and_then(|p| p.to_str()).unwrap_or("")),
                        'f' | 'F' | 'u' | 'U' | 'd' | 'D' | 'n' | 'N' | 'v' | 'm' => (),
                        _ => return None,
                    }
                }
                if !value.is_empty() || arg.is_empty() {
                    argv.push(value);
                }
            }
            if argv.is_empty() {
                return None;
            }
            Some(App {
                desktop_id: desktop.id().map(|id| id.to_string()),
                name,
                argv,
                terminal: desktop.boolean("Terminal"),
                cwd: desktop
                    .string("Path")
                    .map(|v| v.to_string())
                    .filter(|v| !v.is_empty()),
            })
        })
        .collect();
    apps.sort_by_cached_key(|app| app.name.to_lowercase());
    apps
}

impl App {
    fn executable_key(&self) -> String {
        let exe = self
            .argv
            .first()
            .map_or("", |word| word.rsplit('/').next().unwrap_or(word));
        format!("exe:{}", exe.replace('\n', "_"))
    }

    pub fn selection_key(&self) -> String {
        self.desktop_id
            .as_ref()
            .map(|id| format!("desktop:{}", id.replace('\n', "_")))
            .unwrap_or_else(|| self.executable_key())
    }

    pub fn matches_key(&self, key: &str) -> bool {
        if key.starts_with("exe:") {
            self.executable_key() == key
        } else {
            self.selection_key() == key
        }
    }
    pub fn custom(input: &str, terminal: bool) -> Option<Self> {
        let argv = glib::shell_parse_argv(input)
            .ok()?
            .into_iter()
            .map(|v| v.into_string().ok())
            .collect::<Option<Vec<_>>>()?;
        if argv.first().is_none_or(String::is_empty) || argv.iter().any(|v| v == "--next") {
            return None;
        }
        Some(Self {
            desktop_id: None,
            name: input.into(),
            argv,
            terminal,
            cwd: None,
        })
    }

    pub fn append_args(&self, command: &mut std::process::Command, wallet: crate::Wallet) {
        command.args(self.launch_argv(wallet));
    }

    pub fn launch_argv(&self, wallet: crate::Wallet) -> Vec<&str> {
        let mut args = Vec::new();
        if let Some(cwd) = &self.cwd {
            args.extend(["env", "--chdir", cwd.as_str(), "--"]);
        }
        if let Some(option) = wallet.chrome_arg(&self.argv) {
            args.extend([self.argv[0].as_str(), option]);
            args.extend(self.argv[1..].iter().map(String::as_str));
        } else {
            args.extend(self.argv.iter().map(String::as_str));
        }
        args
    }
}
