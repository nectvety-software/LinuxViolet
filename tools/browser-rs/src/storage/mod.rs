//! Persistent state (history, bookmarks, downloads) as plain files under a
//! state directory chosen by the caller; no external database needed.

use std::fs;
use std::io;
use std::path::PathBuf;

pub struct Store {
    root: PathBuf,
}

impl Store {
    pub fn new(root: impl Into<PathBuf>) -> io::Result<Self> {
        let root = root.into();
        fs::create_dir_all(&root)?;
        Ok(Self { root })
    }

    pub fn load_list(&self, name: &str) -> io::Result<Vec<String>> {
        let path = self.root.join(name);
        match fs::read_to_string(path) {
            Ok(s) => Ok(s.lines().filter(|l| !l.is_empty()).map(|l| l.to_string()).collect()),
            Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(Vec::new()),
            Err(e) => Err(e),
        }
    }

    pub fn save_list(&self, name: &str, items: &[String]) -> io::Result<()> {
        let mut s = items.join("\n");
        if !s.is_empty() {
            s.push('\n');
        }
        fs::write(self.root.join(name), s)
    }
}
