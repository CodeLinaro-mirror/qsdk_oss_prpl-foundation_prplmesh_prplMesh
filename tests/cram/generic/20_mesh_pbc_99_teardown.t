Mesh-wide push-button onboarding, restore the saved DUT state:

  $ . "$TESTDIR/mesh_pbc_lib.sh"
  $ R logger -t cram "Starting $TESTFILE"

The Controller saves its store at an instance delete, so the templates go last:

  $ M stop_session
  $ M restore_restart "$UD"
  $ M unlink_template
  $ M restore_templates
  $ M delete_templates
  $ M restore "$AW.PBCInitiationAction"
  $ M restore "$PM.ManagementMode"
  $ M restore "$PM.Enable"
  $ R rm -f "$STATE" "$STATS" "$OUT" "$OUT.now" "$OUT.tmp" "$READY"
