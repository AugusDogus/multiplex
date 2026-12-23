//! Community themes from Open VSX, the open registry of VS Code extensions. Requests carry no Plex
//! token or client identifier.
use std::time::Duration;

use serde::Deserialize;

use super::{Theme, vsix};

const REGISTRY: &str = "https://open-vsx.org";
const RESULTS: usize = 12;
const MAX_SEARCH: usize = 512 * 1024;

#[derive(Clone, Debug, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Extension {
    pub namespace: String,
    pub name: String,
    display_name: Option<String>,
    pub description: Option<String>,
    files: Files,
}

#[derive(Clone, Debug, PartialEq, Eq, Deserialize)]
struct Files {
    download: String,
}

#[derive(Deserialize)]
struct Found {
    extensions: Vec<Extension>,
}

impl Extension {
    pub fn title(&self) -> &str {
        self.display_name.as_deref().unwrap_or(&self.name)
    }

    pub fn id(&self) -> String {
        format!("{}/{}", self.namespace, self.name)
    }

    /// Only the registry's own HTTPS downloads are followed.
    fn is_trusted(&self) -> bool {
        self.files.download.starts_with(&format!("{REGISTRY}/api/"))
    }
}

fn get(url: &str, limit: usize) -> Result<Vec<u8>, String> {
    let agent: ureq::Agent = ureq::Agent::config_builder()
        .timeout_global(Some(Duration::from_secs(20)))
        .https_only(true)
        .build()
        .into();
    let response = agent.get(url).call().map_err(|error| match error {
        ureq::Error::StatusCode(status) => {
            format!("Open VSX could not answer (HTTP {status}). Try again shortly.")
        }
        _ => "Open VSX could not be reached. Check your connection and try again. Your saved themes are unchanged.".into(),
    })?;
    response
        .into_body()
        .with_config()
        .limit(limit as u64)
        .read_to_vec()
        .map_err(|_| "The response from Open VSX was too large or was cut off. Try again, or import a theme file.".into())
}

fn found(body: &[u8]) -> Result<Vec<Extension>, String> {
    let found: Found = serde_json::from_slice(body)
        .map_err(|_| "Open VSX sent a result Multiplex could not read. Try again shortly.")?;
    Ok(found
        .extensions
        .into_iter()
        .filter(Extension::is_trusted)
        .take(RESULTS)
        .collect())
}

pub fn search(query: &str) -> Result<Vec<Extension>, String> {
    let query = url::form_urlencoded::Serializer::new(String::new())
        .append_pair("query", query.trim())
        .append_pair("category", "Themes")
        .append_pair("size", &RESULTS.to_string())
        .append_pair("sortBy", "relevance")
        .finish();
    found(&get(
        &format!("{REGISTRY}/api/-/search?{query}"),
        MAX_SEARCH,
    )?)
}

pub fn install(extension: &Extension) -> Result<Vec<Theme>, String> {
    if !extension.is_trusted() {
        return Err("This extension has an invalid download address. Search again.".into());
    }
    vsix::read(&get(&extension.files.download, vsix::MAX_ARCHIVE)?)
}

#[cfg(test)]
mod tests {
    use super::*;

    type TestResult = Result<(), Box<dyn std::error::Error>>;

    #[test]
    fn results_keep_only_the_registrys_own_downloads() -> TestResult {
        let entry = |name: &str, url: &str| serde_json::json!({"namespace":"dracula","name":name,"files":{"download":url}});
        let body = serde_json::json!({"extensions":[
            entry("ok", "https://open-vsx.org/api/dracula/ok/1.0/file/ok.vsix"),
            entry("elsewhere", "https://example.org/api/x.vsix"),
            entry("lookalike", "https://open-vsx.org.example/api/x.vsix"),
            entry("plain", "http://open-vsx.org/api/x.vsix"),
        ]});
        let found = found(body.to_string().as_bytes())?;
        assert_eq!(found.len(), 1);
        assert_eq!((found[0].title(), &*found[0].id()), ("ok", "dracula/ok"));
        assert!(super::found(b"<html>").is_err());
        Ok(())
    }
}
