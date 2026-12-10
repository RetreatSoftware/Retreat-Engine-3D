//! The platform adapter's engine side on every target (contract `retreat_engine_api::PlatformLink`):
//! hands finished calls to modules as `PlatformReplied` messages, counts them in `PlatformStats`, logs
//! each, and registers `platform.status` and `assert.platform_replies`. The HTTP backend that a
//! linked server uses is native only (`platform/native_platform.rs`).

use bevy::prelude::*;
use retreat_engine_api::{
    AppCommandExt, CommandArgs, CommandOutcome, CommandResult, PLATFORM_CALL_KINDS,
    PLATFORM_ERROR_NO_PLATFORM, PlatformLink, PlatformReplied, PlatformStats,
    add_platform_contract,
};

/// Adds the contract, the reply system and the commands.
pub(crate) struct PlatformLinkPlugin;

impl Plugin for PlatformLinkPlugin {
    fn build(&self, app: &mut App) {
        add_platform_contract(app);
        app.add_systems(PreUpdate, hand_over_platform_replies)
            .register_command("platform.status", "platform.status", status_command)
            .register_command(
                "assert.platform_replies",
                "assert.platform_replies <declare_item_types|grant_item> <ok at least>",
                assert_replies_command,
            );
    }
}

/// Moves finished calls from the backend into messages and stats.
fn hand_over_platform_replies(world: &mut World) {
    let replies = world.resource::<PlatformLink>().take_replies();
    for reply in replies {
        match &reply.outcome {
            Ok(answer) => info!("platform: {} ok: {answer}", reply.call.kind()),
            Err(error) if error.code == PLATFORM_ERROR_NO_PLATFORM => {}
            Err(error) => warn!(
                "platform: {} refused: {}: {}",
                reply.call.kind(),
                error.code,
                error.message
            ),
        }
        world.resource_mut::<PlatformStats>().record(&reply);
        world.write_message(PlatformReplied(reply));
    }
}

fn status_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(0)?;
    let linked = world.resource::<PlatformLink>().is_linked();
    let stats = world.resource::<PlatformStats>();
    info!(
        "platform-status linked={linked} replies={:?}",
        stats.by_kind
    );
    Ok(CommandOutcome::Continue)
}

fn assert_replies_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(2)?;
    let kind: String = args.parse(0, "kind")?;
    let kind = kind.as_str();
    if !PLATFORM_CALL_KINDS.contains(&kind) {
        return Err(args.failure(format!(
            "unknown call kind `{kind}`; one of {}",
            PLATFORM_CALL_KINDS.join(", ")
        )));
    }
    let least: u64 = args.parse(1, "ok at least")?;
    let (ok, failed) = world.resource::<PlatformStats>().of_kind(kind);
    if ok >= least {
        Ok(CommandOutcome::Continue)
    } else {
        Err(args.failure(format!(
            "{ok} `{kind}` calls succeeded ({failed} failed), expected at least {least}"
        )))
    }
}
