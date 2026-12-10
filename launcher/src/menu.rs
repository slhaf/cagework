use crate::{App, Assignment, Launch, Preset, Saved, Wallet, displays::Displays, persist};
use crossterm::event::{self, Event, KeyCode, KeyEventKind, KeyModifiers};
use ratatui::{
    Frame,
    layout::{Constraint, Layout, Rect},
    style::{Color, Modifier, Style, Stylize},
    text::{Line, Span},
    widgets::{List, ListItem, ListState, Paragraph, Tabs},
};
use std::{io, path::Path};

const ACCENT: Color = Color::Cyan;
const TABS: [&str; 4] = ["应用", "自定义组合", "最近启动", "设置"];
const SETTINGS: usize = 3;

pub enum Action {
    Quit,
    Start(Launch),
}

#[derive(Default)]
struct Page {
    query: String,
    row: usize,
}

enum Pending {
    Place(App),
    Move(String),
}

#[derive(Default)]
enum Step {
    #[default]
    Browse,
    Review(Launch),
    Save(Launch, String),
    Displays,
    Wallet(usize),
    Command {
        input: String,
        terminal: bool,
    },
}

#[derive(Default)]
pub struct Menu {
    tab: usize,
    pages: [Page; 3],
    step: Step,
    note: String,
    displays: Displays,
    assignments: Vec<Assignment>,
    slot_focus: bool,
    slot_row: usize,
    settings_row: usize,
    pending: Option<Pending>,
}

pub(crate) fn draw_list(
    frame: &mut Frame,
    area: Rect,
    items: Vec<ListItem<'_>>,
    selected: Option<usize>,
) {
    let mut state = ListState::default().with_selected(selected);
    frame.render_stateful_widget(
        List::new(items)
            .highlight_symbol("› ")
            .highlight_style(Style::new().fg(ACCENT).bold()),
        area,
        &mut state,
    );
}

pub(crate) fn heading(label: impl Into<String>) -> Line<'static> {
    Line::from(vec![
        Span::styled(
            " CAGE ",
            Style::default()
                .fg(Color::Black)
                .bg(ACCENT)
                .add_modifier(Modifier::BOLD),
        ),
        Span::raw(format!("  {}", label.into())),
    ])
}

impl Menu {
    pub fn new(displays: Displays) -> Self {
        Self {
            displays,
            ..Self::default()
        }
    }

    pub fn session_finished(&mut self) {
        self.step = Step::Browse;
        self.slot_focus = false;
        self.pending = None;
        self.note = "会话已结束。可继续选应用，Esc 退出。".into();
    }

    fn slots(&self) -> Vec<String> {
        let mut names = self.displays.ordered();
        for slot in &self.assignments {
            if !names.contains(&slot.output) {
                names.push(slot.output.clone());
            }
        }
        names
    }

    fn labels(&self, apps: &[App], saved: &Saved) -> Vec<(usize, String, String)> {
        if self.tab == SETTINGS {
            return Vec::new();
        }
        let query = self.pages[self.tab].query.to_lowercase();
        let selected: Vec<_> = self
            .assignments
            .iter()
            .map(|slot| slot.app.selection_key())
            .collect();
        let rows: Vec<_> = match self.tab {
            0 => apps
                .iter()
                .enumerate()
                .filter(|(_, app)| !selected.iter().any(|key| app.matches_key(key)))
                .map(|(i, app)| {
                    (
                        i,
                        app.name.clone(),
                        app.argv.first().cloned().unwrap_or_default(),
                    )
                })
                .collect(),
            1 => saved
                .presets
                .iter()
                .enumerate()
                .map(|(i, p)| (i, p.name.clone(), p.launch.label()))
                .collect(),
            _ => saved
                .recent
                .iter()
                .map(|launch| (0, launch.label(), String::new()))
                .collect(),
        };
        rows.into_iter()
            .filter(|(_, title, detail)| {
                let title = title.to_lowercase();
                let detail = detail.to_lowercase();
                query
                    .split_whitespace()
                    .all(|word| title.contains(word) || detail.contains(word))
            })
            .collect()
    }

    fn refresh(&mut self, cage: &Path) {
        if let Err(error) = self.displays.refresh(cage) {
            self.note = format!("扫描屏幕失败：{error}");
        }
        self.slot_row = self.slot_row.min(self.slots().len().saturating_sub(1));
    }

    fn render_start_sheet(&self, frame: &mut Frame, area: Rect) {
        let [title, list] =
            Layout::vertical([Constraint::Length(1), Constraint::Min(1)]).areas(area);
        let title_text = match &self.pending {
            Some(Pending::Place(app)) => format!("放置 {}", app.name),
            Some(Pending::Move(source)) => format!("从 {source} 移到…"),
            None => "启动清单".to_owned(),
        };
        frame.render_widget(Paragraph::new(title_text).fg(ACCENT), title);
        let primary = self.displays.effective_primary();
        let names = self.slots();
        let items = names
            .iter()
            .enumerate()
            .map(|(index, name)| {
                let app = self
                    .assignments
                    .iter()
                    .find(|slot| &slot.output == name)
                    .map_or("空", |slot| slot.app.name.as_str());
                let label = if !self.displays.connected.contains(name) {
                    "（未连接）"
                } else if Some(name) == primary.as_ref() {
                    "（主）"
                } else {
                    ""
                };
                ListItem::new(format!("{}. {name}{label}  {app}", index + 1))
            })
            .collect();
        draw_list(frame, list, items, self.slot_focus.then_some(self.slot_row));
    }

    fn render(&self, frame: &mut Frame, rows: &[(usize, String, String)], wallet: Wallet) {
        let area = frame.area();
        if area.height < 9 || area.width < 30 {
            frame.render_widget(Paragraph::new("Cage · 请放大终端 / Esc 退出"), area);
            return;
        }
        let [header, tabs, input, list, note, help] = Layout::vertical([
            Constraint::Length(1),
            Constraint::Length(2),
            Constraint::Length(2),
            Constraint::Min(2),
            Constraint::Length(1),
            Constraint::Length(1),
        ])
        .areas(area);
        frame.render_widget(Paragraph::new(heading("启动工作台")), header);
        frame.render_widget(
            Tabs::new(TABS)
                .select(self.tab)
                .highlight_style(Style::new().fg(ACCENT).bold())
                .padding("  ", "  "),
            tabs,
        );
        let help_text = match &self.step {
            Step::Browse if self.tab == SETTINGS => {
                frame.render_widget(Paragraph::new("  会话设置"), input);
                let primary = self
                    .displays
                    .effective_primary()
                    .unwrap_or_else(|| "未连接".into());
                draw_list(
                    frame,
                    list,
                    vec![
                        ListItem::new(format!(" 屏幕      主屏：{primary}")),
                        ListItem::new(format!(" 会话钱包  {}", wallet.label())),
                    ],
                    Some(self.settings_row),
                );
                " ↑↓ 选择   Enter 打开   F2 屏幕   F3 钱包   Tab 换页"
            }
            Step::Displays => {
                frame.render_widget(Paragraph::new("  设置 / 屏幕 · 从左到右排列"), input);
                let names = self.displays.ordered();
                let primary = self.displays.effective_primary();
                let items = names
                    .iter()
                    .enumerate()
                    .map(|(i, name)| {
                        let mut tags = String::new();
                        if self.displays.primary.as_ref() == Some(name) {
                            tags.push_str("  [设为主屏]");
                        } else if Some(name) == primary.as_ref() {
                            tags.push_str("  [默认可用主屏]");
                        }
                        if !self.displays.connected.contains(name) {
                            tags.push_str("  [未连接]");
                        }
                        ListItem::new(format!(" {}. {name}{tags}", i + 1))
                    })
                    .collect();
                draw_list(frame, list, items, Some(self.displays.row));
                " ↑↓ 选择   [ / ] 左移/右移   P 设主屏   Ctrl+S 保存   F5 刷新   Esc 返回"
            }
            Step::Browse => {
                frame.render_widget(
                    Paragraph::new(format!("  搜索  ›  {}", self.pages[self.tab].query)),
                    input,
                );
                let mut app_list = list;
                let mut show_apps = true;
                if self.tab == 0 && list.width >= 64 {
                    let [left, right] = Layout::horizontal([
                        Constraint::Percentage(57),
                        Constraint::Percentage(43),
                    ])
                    .areas(list);
                    app_list = left;
                    self.render_start_sheet(frame, right);
                } else if self.tab == 0 && self.slot_focus {
                    self.render_start_sheet(frame, list);
                    show_apps = false;
                }
                if show_apps {
                    if rows.is_empty() {
                        frame.render_widget(Paragraph::new("  没有匹配条目").dark_gray(), app_list);
                    } else {
                        let items = rows
                            .iter()
                            .map(|(_, title, detail)| {
                                ListItem::new(Line::from(vec![
                                    Span::raw(format!(" {title}")),
                                    Span::styled(
                                        format!("   {detail}"),
                                        Style::default().fg(Color::DarkGray),
                                    ),
                                ]))
                            })
                            .collect();
                        draw_list(
                            frame,
                            app_list,
                            items,
                            (!self.slot_focus)
                                .then_some(self.pages[self.tab].row.min(rows.len() - 1)),
                        );
                    }
                }
                if self.tab != 0 {
                    " Tab 换页   ↑↓ 选择   Enter 查看   F2 屏幕   F3 钱包"
                } else if self.slot_focus {
                    if self.pending.is_some() {
                        " ↑↓ 选屏   Enter 放下   M 移动   Del 清除   ← 返回"
                    } else {
                        " ↑↓ 选屏   Enter 启动清单   M 移动   Del 清除   ← 返回   Ctrl+S 保存"
                    }
                } else {
                    if self.assignments.is_empty() {
                        " Enter 开主屏   → 填首个空位   Shift+→ 选屏   Ctrl+N 命令"
                    } else {
                        " Enter 启动清单   → 填首个空位   Shift+→ 选屏   Ctrl+N 命令   Ctrl+S 保存"
                    }
                }
            }
            Step::Wallet(index) => {
                frame.render_widget(
                    Paragraph::new("  设置 / 会话钱包 · 不保存密码").fg(ACCENT),
                    input,
                );
                draw_list(
                    frame,
                    list,
                    Wallet::OPTIONS
                        .into_iter()
                        .map(|mode| ListItem::new(mode.label()))
                        .collect(),
                    Some(*index),
                );
                " ↑↓ 选择   Enter 保存   Esc 返回"
            }
            Step::Review(launch) => {
                frame.render_widget(Paragraph::new("  确认启动").fg(ACCENT), input);
                let lines: Vec<_> = launch
                    .descriptions()
                    .into_iter()
                    .map(|s| Line::raw(format!("  {s}")))
                    .collect();
                frame.render_widget(Paragraph::new(lines), list);
                " Enter 启动   Ctrl+S 存为组合   Ctrl+E 改摆放   Esc 返回"
            }
            Step::Save(_, name) => {
                frame.render_widget(Paragraph::new(format!("  组合名称  ›  {name}")), input);
                " Enter 保存   Esc 返回"
            }
            Step::Command {
                input: value,
                terminal,
            } => {
                let kind = if *terminal { "终端" } else { "直启" };
                frame.render_widget(
                    Paragraph::new(format!("  输入命令（{kind}） ›  {value}")),
                    input,
                );
                " Enter 开主屏   → 填首个空位   Shift+→ 选屏   Ctrl+T 终端/直启"
            }
        };
        frame.render_widget(Paragraph::new(self.note.as_str()).fg(Color::Yellow), note);
        frame.render_widget(Paragraph::new(help_text).fg(Color::Gray), help);
    }

    fn sheet_launch(&self) -> Option<Launch> {
        if self.assignments.is_empty() {
            return None;
        }
        let slots = self.slots();
        let mut assignments = self.assignments.clone();
        assignments.sort_by_key(|slot| slots.iter().position(|name| name == &slot.output));
        Some(Launch::Routed { assignments })
    }

    fn review_sheet(&mut self) {
        if self.assignments.is_empty() {
            self.note = "启动清单还是空的。先选应用，再按 → 添加。".into();
        } else {
            self.step = Step::Review(self.sheet_launch().unwrap());
        }
    }

    fn choose_slots(&mut self, app: Option<App>, cage: &Path) {
        self.refresh(cage);
        self.slot_focus = true;
        self.pending = app.map(Pending::Place);
    }

    fn add_to_sheet(&mut self, app: Option<App>, choose: bool, cage: &Path) {
        let Some(app) = app else {
            self.choose_slots(None, cage);
            return;
        };
        if choose {
            self.choose_slots(Some(app), cage);
            return;
        }
        self.refresh(cage);
        if let Some(output) = self.displays.ordered().into_iter().find(|name| {
            self.displays.connected.contains(name)
                && !self.assignments.iter().any(|slot| &slot.output == name)
        }) {
            self.note = format!("{} → {output}", app.name);
            self.assignments.push(Assignment { output, app });
            self.pages[0] = Page::default();
        } else if self.displays.connected.is_empty() {
            self.note = "没有可用屏幕。".into();
        } else {
            self.note = "已连接的屏幕都占用了；Shift+→ 可手动选择。".into();
        }
    }

    fn drop_pending(&mut self, target: &str) {
        if !self.displays.connected.iter().any(|name| name == target) {
            self.note = format!("{target} 未连接。");
            return;
        }
        match self.pending.take() {
            Some(Pending::Place(app)) => {
                if let Some(slot) = self
                    .assignments
                    .iter_mut()
                    .find(|slot| slot.output == target)
                {
                    slot.app = app;
                } else {
                    self.assignments.push(Assignment {
                        output: target.to_owned(),
                        app,
                    });
                }
                self.pages[0] = Page::default();
            }
            Some(Pending::Move(source)) if source != target => {
                for slot in &mut self.assignments {
                    if slot.output == source {
                        slot.output = target.to_owned();
                    } else if slot.output == target {
                        slot.output = source.clone();
                    }
                }
            }
            Some(Pending::Move(_)) => (),
            None => {
                self.review_sheet();
                return;
            }
        }
        self.slot_focus = false;
    }

    pub fn pick(
        &mut self,
        apps: &[App],
        saved: &mut Saved,
        path: &Path,
        cage: &Path,
    ) -> io::Result<Action> {
        self.refresh(cage);
        let mut terminal = ratatui::try_init()?;
        let action = self.run(&mut terminal, apps, saved, path, cage);
        let restored = ratatui::try_restore();
        match (action, restored) {
            (Ok(action), Ok(())) => Ok(action),
            (Err(error), _) | (_, Err(error)) => Err(error),
        }
    }

    fn run(
        &mut self,
        tty: &mut ratatui::DefaultTerminal,
        apps: &[App],
        saved: &mut Saved,
        path: &Path,
        cage: &Path,
    ) -> io::Result<Action> {
        loop {
            let rows = self.labels(apps, saved);
            tty.draw(|frame| self.render(frame, &rows, saved.wallet))?;
            let Event::Key(key) = event::read()? else {
                continue;
            };
            if key.kind == KeyEventKind::Release {
                continue;
            }
            let ctrl = key.modifiers.contains(KeyModifiers::CONTROL);
            if ctrl && key.code == KeyCode::Char('c') {
                return Ok(Action::Quit);
            }
            self.note.clear();

            match &mut self.step {
                Step::Browse => {
                    let target_tab = match key.code {
                        KeyCode::Tab => Some((self.tab + 1) % TABS.len()),
                        KeyCode::BackTab => Some((self.tab + TABS.len() - 1) % TABS.len()),
                        _ => None,
                    };
                    if let Some(tab) = target_tab {
                        self.tab = tab;
                        self.slot_focus = false;
                        self.pending = None;
                        if tab == SETTINGS || tab == 0 {
                            self.refresh(cage);
                        }
                        continue;
                    }
                    if key.code == KeyCode::F(2) {
                        self.tab = SETTINGS;
                        self.step = Step::Displays;
                        self.slot_focus = false;
                        self.pending = None;
                        self.refresh(cage);
                        continue;
                    }
                    if key.code == KeyCode::F(3) {
                        self.step = Step::Wallet(saved.wallet as usize);
                        continue;
                    }
                    if self.tab == SETTINGS {
                        match key.code {
                            KeyCode::Esc => return Ok(Action::Quit),
                            KeyCode::Up => self.settings_row = 0,
                            KeyCode::Down => self.settings_row = 1,
                            KeyCode::Enter if self.settings_row == 0 => {
                                self.step = Step::Displays;
                                self.refresh(cage);
                            }
                            KeyCode::Enter => self.step = Step::Wallet(saved.wallet as usize),
                            _ => (),
                        }
                        continue;
                    }
                    if self.tab == 0 && ctrl && key.code == KeyCode::Char('s') && self.pending.is_none() {
                        if let Some(launch) = self.sheet_launch() {
                            self.step = Step::Save(launch, String::new());
                        } else {
                            self.note = "启动清单还是空的。".into();
                        }
                        continue;
                    }
                    if self.tab == 0 && key.code == KeyCode::Enter && self.pending.is_none() {
                        if let Some(launch) = self.sheet_launch() {
                            return Ok(Action::Start(launch));
                        }
                    }
                    if self.tab == 0 && self.slot_focus {
                        let names = self.slots();
                        let selected = names.get(self.slot_row);
                        match key.code {
                            KeyCode::Left | KeyCode::Esc => {
                                self.slot_focus = false;
                                self.pending = None;
                            }
                            KeyCode::Up => self.slot_row = self.slot_row.saturating_sub(1),
                            KeyCode::Down => {
                                self.slot_row =
                                    (self.slot_row + 1).min(names.len().saturating_sub(1))
                            }
                            KeyCode::Enter => {
                                if let Some(name) = selected {
                                    self.drop_pending(name);
                                }
                            }
                            KeyCode::Delete => {
                                if let Some(name) = selected {
                                    self.assignments.retain(|slot| &slot.output != name);
                                    self.slot_row =
                                        self.slot_row.min(self.slots().len().saturating_sub(1));
                                    self.pending = None;
                                }
                            }
                            KeyCode::Char('m' | 'M') if !ctrl => {
                                if let Some(name) = selected.filter(|name| {
                                    self.assignments.iter().any(|slot| &slot.output == *name)
                                }) {
                                    self.pending = Some(Pending::Move(name.clone()));
                                }
                            }
                            _ => (),
                        }
                        continue;
                    }
                    let page = &mut self.pages[self.tab];
                    let selection = rows
                        .get(page.row.min(rows.len().saturating_sub(1)))
                        .map(|row| row.0);
                    match key.code {
                        KeyCode::Esc => return Ok(Action::Quit),
                        KeyCode::Up => {
                            page.row = page.row.min(rows.len().saturating_sub(1)).saturating_sub(1)
                        }
                        KeyCode::Down => {
                            page.row = (page.row + 1).min(rows.len().saturating_sub(1))
                        }
                        KeyCode::Home => page.row = 0,
                        KeyCode::End => page.row = rows.len().saturating_sub(1),
                        KeyCode::Backspace => {
                            page.query.pop();
                            page.row = 0;
                        }
                        KeyCode::Char('u') if ctrl => {
                            page.query.clear();
                            page.row = 0;
                        }
                        KeyCode::Char('n') if ctrl && self.tab == 0 => {
                            self.step = Step::Command {
                                input: String::new(),
                                terminal: true,
                            };
                        }
                        KeyCode::Right if self.tab == 0 => {
                            self.add_to_sheet(
                                selection.map(|index| apps[index].clone()),
                                key.modifiers.contains(KeyModifiers::SHIFT),
                                cage,
                            );
                        }
                        KeyCode::Enter => {
                            if let Some(index) = selection {
                                match self.tab {
                                    0 => {
                                        return Ok(Action::Start(Launch::pair(
                                            apps[index].clone(),
                                            None,
                                        )));
                                    }
                                    1 => {
                                        self.step =
                                            Step::Review(saved.presets[index].launch.clone())
                                    }
                                    _ => {
                                        self.step =
                                            Step::Review(saved.recent.as_ref().unwrap().clone())
                                    }
                                }
                            }
                        }
                        KeyCode::Char(ch) if !ctrl => {
                            page.query.push(ch);
                            page.row = 0;
                        }
                        _ => (),
                    }
                }
                Step::Displays => {
                    let names = self.displays.ordered();
                    match key.code {
                        KeyCode::Esc => self.step = Step::Browse,
                        KeyCode::Up => self.displays.row = self.displays.row.saturating_sub(1),
                        KeyCode::Down => {
                            self.displays.row =
                                (self.displays.row + 1).min(names.len().saturating_sub(1))
                        }
                        KeyCode::Char('[') => self.displays.shift(-1),
                        KeyCode::Char(']') => self.displays.shift(1),
                        KeyCode::F(5) => self.refresh(cage),
                        KeyCode::Char('p' | 'P') if !ctrl => {
                            self.displays.primary = names.get(self.displays.row).cloned()
                        }
                        KeyCode::Char('s') if ctrl => {
                            self.note = match self.displays.save() {
                                Ok(()) => "屏幕顺序和主屏已保存。".into(),
                                Err(error) => format!("未保存：{error}"),
                            };
                        }
                        _ => (),
                    }
                }
                Step::Wallet(index) => match key.code {
                    KeyCode::Esc => self.step = Step::Browse,
                    KeyCode::Up => *index = index.saturating_sub(1),
                    KeyCode::Down => *index = (*index + 1).min(Wallet::OPTIONS.len() - 1),
                    KeyCode::Enter => {
                        let previous = saved.wallet;
                        saved.wallet = Wallet::OPTIONS[*index];
                        match persist(path, saved) {
                            Ok(()) => {
                                self.step = Step::Browse;
                                self.note = format!("会话钱包：{}", saved.wallet.label());
                            }
                            Err(error) => {
                                saved.wallet = previous;
                                self.note = format!("未保存：{error}");
                            }
                        }
                    }
                    _ => (),
                },
                Step::Command { input, terminal } => match key.code {
                    KeyCode::Esc => self.step = Step::Browse,
                    KeyCode::Backspace => {
                        input.pop();
                    }
                    KeyCode::Char('t') if ctrl => *terminal = !*terminal,
                    KeyCode::Enter | KeyCode::Right => {
                        if let Some(app) = App::custom(input, *terminal) {
                            self.step = Step::Browse;
                            if key.code == KeyCode::Right {
                                self.add_to_sheet(
                                    Some(app),
                                    key.modifiers.contains(KeyModifiers::SHIFT),
                                    cage,
                                );
                            } else {
                                return Ok(Action::Start(Launch::pair(app, None)));
                            }
                        } else {
                            self.note = "无效命令：检查引号和参数。".into();
                        }
                    }
                    KeyCode::Char(ch) if !ctrl => input.push(ch),
                    _ => (),
                },
                Step::Review(launch) => match key.code {
                    KeyCode::Esc => self.step = Step::Browse,
                    KeyCode::Enter => {
                        let launch = launch.clone();
                        self.step = Step::Browse;
                        return Ok(Action::Start(launch));
                    }
                    KeyCode::Char('s') if ctrl => {
                        self.step = Step::Save(launch.clone(), String::new())
                    }
                    KeyCode::Char('e') if ctrl => {
                        if let Launch::Routed { assignments } = launch {
                            self.assignments = assignments.clone();
                            self.step = Step::Browse;
                            self.tab = 0;
                            self.choose_slots(None, cage);
                        }
                    }
                    _ => (),
                },
                Step::Save(launch, title) => match key.code {
                    KeyCode::Esc => self.step = Step::Review(launch.clone()),
                    KeyCode::Backspace => {
                        title.pop();
                    }
                    KeyCode::Enter if !title.trim().is_empty() => {
                        let title = title.trim().to_owned();
                        let launch = launch.clone();
                        if saved.presets.iter().any(|preset| preset.name == title) {
                            self.note = "已有同名组合，请换一个名字。".into();
                            continue;
                        }
                        saved.presets.push(Preset {
                            name: title,
                            launch: launch.clone(),
                        });
                        if let Err(error) = persist(path, saved) {
                            saved.presets.pop();
                            self.note = format!("保存失败：{error}");
                            continue;
                        }
                        self.step = Step::Review(launch);
                        self.note = "已存到「自定义组合」。".into();
                    }
                    KeyCode::Char(ch) if !ctrl => title.push(ch),
                    _ => (),
                },
            }
        }
    }
}
