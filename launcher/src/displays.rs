use std::{
    env, fs, io,
    path::{Path, PathBuf},
    process::Command,
};

#[derive(Default)]
pub struct Displays {
    pub connected: Vec<String>,
    pub order: Vec<String>,
    pub primary: Option<String>,
    pub row: usize,
}

impl Displays {
    fn config_path() -> io::Result<PathBuf> {
        let root = env::var_os("XDG_CONFIG_HOME")
            .map(PathBuf::from)
            .filter(|path| path.is_absolute())
            .or_else(|| env::var_os("HOME").map(|home| PathBuf::from(home).join(".config")))
            .ok_or_else(|| io::Error::other("HOME is not set"))?;
        Ok(root.join("cage/outputs.conf"))
    }

    pub fn load() -> io::Result<Self> {
        let mut displays = Self::default();
        let mut legacy = [None, None];
        match fs::read_to_string(Self::config_path()?) {
            Ok(config) => {
                for line in config.lines().map(str::trim_start) {
                    if let Some(value) = line.strip_prefix("order=") {
                        displays.order = value
                            .split(',')
                            .filter(|name| !name.is_empty())
                            .map(str::to_owned)
                            .collect();
                    } else if let Some(value) = line.strip_prefix("primary=") {
                        displays.primary = Some(value.to_owned());
                    } else if let Some(value) = line.strip_prefix("left=") {
                        legacy[0] = Some(value.to_owned());
                    } else if let Some(value) = line.strip_prefix("right=") {
                        legacy[1] = Some(value.to_owned());
                    }
                }
            }
            Err(error) if error.kind() == io::ErrorKind::NotFound => (),
            Err(error) => return Err(error),
        }
        if displays.order.is_empty() {
            displays.order = legacy.into_iter().flatten().collect();
        }
        Ok(displays)
    }

    pub fn refresh(&mut self, cage: &Path) -> io::Result<()> {
        let output = Command::new(cage).arg("--list-outputs").output()?;
        if !output.status.success() {
            self.connected.clear();
            return Err(io::Error::other(
                String::from_utf8_lossy(&output.stderr).trim().to_owned(),
            ));
        }
        self.connected = String::from_utf8_lossy(&output.stdout)
            .lines()
            .map(str::to_owned)
            .collect();
        self.row = self.row.min(self.ordered().len().saturating_sub(1));
        Ok(())
    }

    pub fn ordered(&self) -> Vec<String> {
        let mut names = self.order.clone();
        for name in &self.connected {
            if !names.contains(name) {
                names.push(name.clone());
            }
        }
        names
    }

    pub fn effective_primary(&self) -> Option<String> {
        self.primary
            .as_ref()
            .filter(|name| self.connected.contains(name))
            .cloned()
            .or_else(|| {
                self.ordered()
                    .into_iter()
                    .find(|name| self.connected.contains(name))
            })
    }

    pub fn shift(&mut self, direction: isize) {
        let mut order = self.ordered();
        let Some(target) = self
            .row
            .checked_add_signed(direction)
            .filter(|index| *index < order.len())
        else {
            return;
        };
        order.swap(self.row, target);
        self.row = target;
        self.order = order;
    }

    pub fn save(&self) -> io::Result<()> {
        let order = self.ordered();
        if order.is_empty() {
            return Err(io::Error::other("未找到屏幕"));
        }
        let path = Self::config_path()?;
        fs::create_dir_all(path.parent().unwrap())?;
        let staging = path.with_extension(format!("{}.tmp", std::process::id()));
        let mut text = format!("order={}\n", order.join(","));
        if let Some(primary) = &self.primary {
            text.push_str(&format!("primary={primary}\n"));
        }
        fs::write(&staging, text)?;
        fs::rename(staging, path)
    }
}
