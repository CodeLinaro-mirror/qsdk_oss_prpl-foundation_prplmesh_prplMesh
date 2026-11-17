Create R alias:

  $ alias R="${CRAM_REMOTE_COMMAND:-}"

  $ R logger -t cram "Starting $TESTFILE"

Print the owner of an IEEE1905 parameter in obuspa:

  $ ieee1905_owner() { R obuspa -f /etc/obuspa.db -c dump datamodel | awk '$1 == "Device.IEEE1905.Network.Status" {print $2}'; }

Run the controller:

  $ MODE=$(R "ba-cli -l X_PRPLWARE-COM_ProcessManager.PrplMesh.ManagementMode?" | tr -d '\n')
  $ R "ba-cli -l 'X_PRPLWARE-COM_ProcessManager.PrplMesh.ManagementMode=\"Multi-AP-Controller-and-Agent\"'" > /dev/null
  $ sleep 40
  $ ieee1905_owner
  proto::prplmesh-controller

Restart obuspa. The controller retries after 5-10 s and again after 10-20 s:

  $ PID=$(R pidof beerocks_controller)
  $ R "service obuspa restart" > /dev/null
  $ sleep 40

The same controller process must register again with the same endpoint ID:

  $ ieee1905_owner
  proto::prplmesh-controller
  $ [ "$(R pidof beerocks_controller)" = "$PID" ]

It must register only Device.IEEE1905. there:

  $ R obuspa -f /etc/obuspa.db -c dump datamodel | grep -E "^(Device\.)?X_PRPLWARE-COM_Controller\."
  [1]

Restore the original mode:

  $ R "ba-cli -l 'X_PRPLWARE-COM_ProcessManager.PrplMesh.ManagementMode=\"$MODE\"'" > /dev/null
  $ sleep 30

  $ R logger -t cram "$TESTFILE finished!"
