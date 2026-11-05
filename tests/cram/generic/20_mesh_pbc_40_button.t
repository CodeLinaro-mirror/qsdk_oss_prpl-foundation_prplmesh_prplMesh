Mesh-wide push-button onboarding, a press on the Agent of the DUT:

  $ . "$TESTDIR/mesh_pbc_lib.sh"
  $ R logger -t cram "Starting $TESTFILE"
  $ R test -f "$READY" || exit 80
  $ T=$(M tpl cram)
  $ M ready 300
  $ M keep "$AW.PBCInitiationAction"
  $ M get "$AW.PBCInitiationAction"
  NotifyController

Button press, InitiateWPSPBC() without Action:

  $ M within 5 call "$AW.InitiateWPSPBC()"
  $ M poll "${T}Status.State" InProgress 5
  $ M get "${T}Status.PBCSessionID" | grep -F "$(M get "$NW.ID")-"
  ([0-9a-f]{2}:){5}[0-9a-f]{2}-[0-9a-f]{4} (re)
  $ M poll "${T}Status.State" Idle 15
  $ M get "${T}Status.Result"
  Error_Timeout

Button press with ButtonPressScope RequestingDevice: the session arms only the
BSSs of the Agent of the DUT, and the Request comes from the Controller AL MAC:

  $ M put "${T}ButtonPressScope" RequestingDevice
  $ M stats_mark "$T"
  $ M within 5 call "$AW.InitiateWPSPBC()"
  $ M poll "${T}Status.State" InProgress 5
  $ M get "${T}Status.PBCSessionID" | grep -F "$(M get "$NW.ID")-"
  ([0-9a-f]{2}:){5}[0-9a-f]{2}-[0-9a-f]{4} (re)
  $ M poll "${T}Status.State" Idle 15
  $ M get "${T}Status.Result"
  Error_Timeout
  $ M stats_delta "$T"
  Sessions+1
  Timeouts+1
  $ M put "${T}ButtonPressScope" MeshWide
  $ M get "${T}ButtonPressScope"
  MeshWide

Action TriggerLocal: WPS on the Agent of the DUT only, no session, and
PBCInitiationAction does not change:

  $ M within 5 call "$AW.InitiateWPSPBC(Action=\"TriggerLocal\")"
  $ sleep 3
  $ M get "${T}Status.State"
  Idle
  $ M stats_delta "$T"
  $ M get "$AW.PBCInitiationAction"
  NotifyController
  $ M cancel_wps
  $ M ready 300

PBCInitiationAction TriggerLocal, and Action NotifyController: a session:

  $ M put "$AW.PBCInitiationAction" TriggerLocal
  $ M within 5 call "$AW.InitiateWPSPBC(Action=\"NotifyController\")"
  $ M poll "${T}Status.State" InProgress 5
  $ M poll "${T}Status.State" Idle 15
  $ M get "${T}Status.Result"
  Error_Timeout
  $ M stats_delta "$T"
  Sessions+1
  Timeouts+1
  $ M get "$AW.PBCInitiationAction"
  TriggerLocal
  $ M put "$AW.PBCInitiationAction" NotifyController
  $ M get "$AW.PBCInitiationAction"
  NotifyController

Action that is not valid: an error and no session:

  $ M call "$AW.InitiateWPSPBC(Action=\"Local\")"
  error 10
  $ M call "$AW.InitiateWPSPBC(Action=\"\")"
  error 10
  $ sleep 3
  $ M get "${T}Status.State"
  Idle
  $ M stats_delta "$T"
  $ M get "$AW.PBCInitiationAction"
  NotifyController
