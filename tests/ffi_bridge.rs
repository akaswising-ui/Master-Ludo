use master_ludo::{
    ml_game_destroy, ml_game_move, ml_game_new, ml_game_roll, ml_game_snapshot, MlSnapshot,
};

#[test]
fn cpp_abi_round_trip_keeps_rust_as_the_rules_authority() {
    let game = ml_game_new(2);
    assert!(!game.is_null());

    let mut snapshot: MlSnapshot = unsafe { std::mem::zeroed() };
    assert_eq!(ml_game_snapshot(game, &mut snapshot), 0);
    assert_eq!(snapshot.player_count, 2);
    assert_eq!(snapshot.current_player, 0);
    assert_eq!(snapshot.phase, 0);
    assert_eq!(snapshot.dice, -1);
    assert_eq!(snapshot.legal_mask, 0);

    assert_eq!(ml_game_roll(game, 6), 0);
    assert_eq!(ml_game_snapshot(game, &mut snapshot), 0);
    assert_eq!(snapshot.phase, 1);
    assert_eq!(snapshot.dice, 6);
    assert_eq!(snapshot.legal_mask, 0b1111);

    assert_eq!(ml_game_move(game, 0), 0);
    assert_eq!(ml_game_snapshot(game, &mut snapshot), 0);
    assert_eq!(snapshot.token_progress[0], 0);
    assert_eq!(snapshot.current_player, 0);
    assert_eq!(snapshot.phase, 0);
    assert_eq!(snapshot.dice, -1);

    ml_game_destroy(game);
}

#[test]
fn ffi_rejects_bad_inputs_without_panicking() {
    let game = ml_game_new(2);
    let mut snapshot: MlSnapshot = unsafe { std::mem::zeroed() };

    assert_eq!(ml_game_roll(game, 0), 2);
    assert_eq!(ml_game_roll(game, 7), 2);
    assert_eq!(ml_game_move(game, 4), 2);
    assert_eq!(ml_game_snapshot(game, &mut snapshot), 0);
    assert_eq!(snapshot.current_player, 0);
    assert_eq!(snapshot.phase, 0);

    ml_game_destroy(game);
}
