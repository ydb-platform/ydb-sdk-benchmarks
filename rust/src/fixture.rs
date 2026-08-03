use anyhow::{Context, Result};
use ydb::{Client, CreateTopicOptions, QueryClient, TopicClient};

use crate::connection;

pub(crate) struct TopicFixture {
    client: TopicClient,
    path: String,
}

impl TopicFixture {
    pub(crate) async fn recreate(
        client: &Client,
        name: &str,
        options: CreateTopicOptions,
    ) -> Result<Self> {
        let path = connection::resource_path(&client.database(), name);
        let mut topic_client = client.topic_client();
        let _ = topic_client.drop_topic(path.clone()).await;
        topic_client
            .create_topic(path.clone(), options)
            .await
            .with_context(|| format!("failed to create benchmark topic {path}"))?;

        Ok(Self {
            client: topic_client,
            path,
        })
    }

    pub(crate) fn client(&mut self) -> &mut TopicClient {
        &mut self.client
    }

    pub(crate) fn path(&self) -> &str {
        &self.path
    }

    pub(crate) async fn cleanup(mut self) {
        if let Err(error) = self.client.drop_topic(self.path.clone()).await {
            eprintln!(
                "warning: failed to clean up benchmark topic {}: {error}",
                self.path
            );
        }
    }
}

pub(crate) struct TableFixture {
    client: QueryClient,
    path: String,
}

impl TableFixture {
    pub(crate) async fn recreate(client: QueryClient, path: String, schema: &str) -> Result<Self> {
        execute_ddl(&client, format!("DROP TABLE IF EXISTS `{path}`"))
            .await
            .with_context(|| format!("failed to remove stale benchmark table {path}"))?;
        execute_ddl(&client, format!("CREATE TABLE `{path}` ({schema})"))
            .await
            .with_context(|| format!("failed to create benchmark table {path}"))?;
        Ok(Self { client, path })
    }

    pub(crate) async fn cleanup(self) {
        if let Err(error) = execute_ddl(
            &self.client,
            format!("DROP TABLE IF EXISTS `{}`", self.path),
        )
        .await
        {
            eprintln!(
                "warning: failed to clean up benchmark table {}: {error}",
                self.path
            );
        }
    }
}

async fn execute_ddl(client: &QueryClient, query: String) -> ydb::YdbResult<()> {
    client.clone().exec(query).await
}
