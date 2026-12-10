use gio::glib::variant::ToVariant;
use serde::{Deserialize, Serialize};

#[derive(Clone, Copy, Default, Deserialize, Serialize)]
#[serde(rename_all = "kebab-case")]
pub enum Wallet {
    #[default]
    Inherit,
    KWallet6,
    SecretService,
}

impl Wallet {
    pub const OPTIONS: [Self; 3] = [Self::Inherit, Self::KWallet6, Self::SecretService];

    pub fn label(self) -> &'static str {
        match self {
            Self::Inherit => "跟随系统（不主动启动服务）",
            Self::KWallet6 => "KWallet 6",
            Self::SecretService => "Secret Service",
        }
    }

    pub fn prepare(self) -> Result<(), gio::glib::Error> {
        let name = match self {
            Self::Inherit => return Ok(()),
            Self::KWallet6 => "org.kde.kwalletd6",
            Self::SecretService => "org.freedesktop.secrets",
        };
        let bus = gio::bus_get_sync(gio::BusType::Session, gio::Cancellable::NONE)?;
        let call = |method, args: &gio::glib::Variant| {
            bus.call_sync(
                Some("org.freedesktop.DBus"),
                "/org/freedesktop/DBus",
                "org.freedesktop.DBus",
                method,
                Some(args),
                None,
                gio::DBusCallFlags::NONE,
                3000,
                gio::Cancellable::NONE,
            )
        };
        if !call("NameHasOwner", &(name,).to_variant())?
            .get::<(bool,)>()
            .is_some_and(|v| v.0)
        {
            call("StartServiceByName", &(name, 0u32).to_variant())?;
        }
        Ok(())
    }

    pub fn chrome_arg(self, argv: &[String]) -> Option<&'static str> {
        let exe = argv.first()?.rsplit('/').next()?;
        if !matches!(
            exe,
            "google-chrome" | "google-chrome-stable" | "chromium" | "chromium-browser"
        ) || argv
            .iter()
            .any(|arg| arg == "--password-store" || arg.starts_with("--password-store="))
        {
            return None;
        }
        match self {
            Self::Inherit => None,
            Self::KWallet6 => Some("--password-store=kwallet6"),
            Self::SecretService => Some("--password-store=gnome-libsecret"),
        }
    }
}
