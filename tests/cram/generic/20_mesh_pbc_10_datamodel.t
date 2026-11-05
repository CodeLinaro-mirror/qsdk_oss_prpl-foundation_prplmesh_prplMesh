Mesh-wide push-button onboarding, Controller data model:

  $ . "$TESTDIR/mesh_pbc_lib.sh"
  $ R logger -t cram "Starting $TESTFILE"
  $ R test -f "$READY" || exit 80
  $ T=$(M tpl cram)
  $ A=$(M agent)

Values of the template "cram":

  $ M show "$T" PBCTemplateID Enable PushButtonMethod ListenDuration ButtonPressScope WPS.DevicePasswordID WPS.DevicePassword
  PBCTemplateID=cram
  Enable=1
  PushButtonMethod=WPS
  ListenDuration=5
  ButtonPressScope=MeshWide
  WPS.DevicePasswordID=4
  WPS.DevicePassword=
  $ M get "${T}Status.State"
  Idle

Defaults of a new instance:

  $ R "ba-cli -j -l '$PT.+{PBCTemplateID=\"cram-default\"}'" | sed '/^$/d'
  {"X_PRPLWARE-COM_Templates.X_PRPLWARE-COM_MeshPBCTemplate.\d+.":{"PBCTemplateID":"cram-default"}} (re)
  $ D=$(M tpl cram-default)
  $ M show "$D" Enable PushButtonMethod ListenDuration ButtonPressScope WPS.DevicePasswordID WPS.DevicePassword
  Enable=1
  PushButtonMethod=WPS
  ListenDuration=120
  ButtonPressScope=MeshWide
  WPS.DevicePasswordID=4
  WPS.DevicePassword=
  $ M show "${D}Status." State Result FailureReason EnrolleeMACAddress BSSID TimeStamp PBCSessionID MaxHistoryEntries HistoryNumberOfEntries
  State=Idle
  Result=
  FailureReason=0
  EnrolleeMACAddress=
  BSSID=
  TimeStamp=0001-01-01T00:00:00Z
  PBCSessionID=
  MaxHistoryEntries=10
  HistoryNumberOfEntries=0
  $ M show "${D}Stats." Sessions Successes Timeouts NotReady InvalidInput OtherFailures Canceled
  Sessions=0
  Successes=0
  Timeouts=0
  NotReady=0
  InvalidInput=0
  OtherFailures=0
  Canceled=0
  $ R ba-cli -l "${D}-" 2>&1 | errors
  $ M tpl cram-default

UUID-E format:

  $ U=$(M get "$TT.Network.X_PRPLWARE-COM_MeshPBCUUID_E")
  $ echo "$U"
  [0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12} (re)

Agent capability and WPS status:

  $ M show "$A" X_PRPLWARE-COM_MeshWidePBCOnboardingSupport WPS.Status
  X_PRPLWARE-COM_MeshWidePBCOnboardingSupport=1
  WPS.Status=Configured
  $ M show "Device.WiFi.DataElements.${A#X_PRPLWARE-COM_WiFiController.}" X_PRPLWARE-COM_MeshWidePBCOnboardingSupport WPS.Status
  X_PRPLWARE-COM_MeshWidePBCOnboardingSupport=1
  WPS.Status=Configured

Template references:

  $ S=$(M ssc_path)
  $ M get "${T}SSCTemplateReferences" | grep -Fx "$S"
  X_PRPLWARE-COM_Templates\.SSCTemplate\.\d+ (re)
  $ M get "$TT.Network.X_PRPLWARE-COM_PrimaryMeshPBCTemplateReference" | grep -Fx "${T%.}"
  X_PRPLWARE-COM_Templates\.X_PRPLWARE-COM_MeshPBCTemplate\.\d+ (re)

One enabled template for each SSCTemplate. An enabled template that lists
ssc-private with the other prefix is rejected; a disabled one is accepted:

  $ R "ba-cli -l '$PT.+{PBCTemplateID=\"cram-overlap\", Enable=1, SSCTemplateReferences=\"Device.WiFi.Templates.${S#"$TT".}\"}'" 2>&1 | errors
  error 10
  $ M tpl cram-overlap
  $ R "ba-cli -j -l '$PT.+{PBCTemplateID=\"cram-overlap\", Enable=0, SSCTemplateReferences=\"Device.WiFi.Templates.${S#"$TT".}\"}'" | sed '/^$/d'
  {"X_PRPLWARE-COM_Templates.X_PRPLWARE-COM_MeshPBCTemplate.\d+.":{"PBCTemplateID":"cram-overlap"}} (re)
  $ O=$(M tpl cram-overlap)
  $ M put "${O}Enable" 1
  error 10
  $ M put "${O}SSCTemplateReferences" "$S,$TT.SSCTemplate.999"
  error 10
  $ M put "${O}SSCTemplateReferences" "$S,"
  error 10
  $ M show "$O" Enable SSCTemplateReferences
  Enable=0
  SSCTemplateReferences=Device\.WiFi\.Templates\.SSCTemplate\.\d+ (re)
  $ R ba-cli -l "${O}-" 2>&1 | errors
  $ M tpl cram-overlap
  $ M get "${T}SSCTemplateReferences" | grep -Fx "$S"
  X_PRPLWARE-COM_Templates\.SSCTemplate\.\d+ (re)

Rejected writes:

  $ M put "${T}ListenDuration" 0
  error 10
  $ M put "${T}PushButtonMethod" FOO
  error 10
  $ M put "${T}PushButtonMethod" ""
  error 10
  $ M put "${T}PBCTemplateID" ""
  error 10
  $ M put "${T}ButtonPressScope" Local
  error 10
  $ M put "${T}ButtonPressScope" ""
  error 10
  $ R "ba-cli -l '$PT.+{PBCTemplateID=\"cram\"}'" 2>&1 | errors
  error 13
  $ M put "$TT.Network.X_PRPLWARE-COM_MeshPBCUUID_E" asdf
  error 10
  $ M put "$TT.Network.X_PRPLWARE-COM_MeshPBCUUID_E" ""
  error 10
  $ M put "${T}Status.State" InProgress
  error 15
  $ M put "${T}Stats.Sessions" 5
  error 15
  $ R "ba-cli -l '${T}Status.History.+{PBCSessionID=\"cram\"}'" 2>&1 | errors
  error 11
  $ M put "${T}Status.HistoryNumberOfEntries" 3
  error 15
  $ M put "${A}X_PRPLWARE-COM_MeshWidePBCOnboardingSupport" 0
  error 15

Values after the rejected writes:

  $ M show "$T" PBCTemplateID PushButtonMethod ListenDuration ButtonPressScope Status.State
  PBCTemplateID=cram
  PushButtonMethod=WPS
  ListenDuration=5
  ButtonPressScope=MeshWide
  Status.State=Idle
  $ M get "$TT.Network.X_PRPLWARE-COM_MeshPBCUUID_E" | grep -Fx "$U"
  [0-9a-fA-F-]{36} (re)
  $ M get "${A}X_PRPLWARE-COM_MeshWidePBCOnboardingSupport"
  1
  $ R "ba-cli -l '$PT.*.PBCTemplateID?'" | grep -c '^cram$'
  1

Agent push-button action: the default, the rejected writes, and the press
has no object of its own:

  $ M get "$AW.PBCInitiationAction"
  NotifyController
  $ M put "$AW.PBCInitiationAction" Local
  error 10
  $ M put "$AW.PBCInitiationAction" ""
  error 10
  $ M get "$AW.PBCInitiationAction"
  NotifyController
  $ R ba-cli -l "X_PRPLWARE-COM_Agent.MeshWidePBCOnboarding.?" 2>&1 | grep -c "not found"
  1
