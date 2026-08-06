use std::env;

use anyhow::{Context, Result};
use ydb::{Client, ClientBuilder, FromEnvCredentials, SessionPoolSettings};

const CONNECTION_STRING_ENV: &str = "YDB_CONNECTION_STRING";

pub(crate) fn resource_path(database: &str, name: &str) -> String {
    format!("{}/{}", database.trim_end_matches('/'), name)
}

#[bon::builder]
pub(crate) async fn connect(query_session_pool_size: Option<usize>) -> Result<Client> {
    let connection_string = env::var(CONNECTION_STRING_ENV)
        .with_context(|| format!("{CONNECTION_STRING_ENV} is not set"))?;
    let credentials =
        FromEnvCredentials::new().context("failed to load YDB credentials from environment")?;
    let client = ClientBuilder::new_from_connection_string(&connection_string)
        .context("failed to parse YDB connection string")?
        .with_credentials(credentials)
        .build()
        .await
        .context("failed to create YDB client")?;

    match query_session_pool_size {
        Some(size) => client
            .with_session_pool(
                SessionPoolSettings::new()
                    .with_limit(size)
                    .with_warm_up(size),
            )
            .await
            .context("failed to initialize Query session pool"),
        None => Ok(client),
    }
}
