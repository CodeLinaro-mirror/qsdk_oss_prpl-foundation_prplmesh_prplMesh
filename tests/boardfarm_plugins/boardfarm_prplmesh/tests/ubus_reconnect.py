# SPDX-License-Identifier: BSD-2-Clause-Patent
# SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
# This code is subject to the terms of the BSD+Patent license.
# See LICENSE file for more details.

import subprocess
import time

from .prplmesh_base_test import PrplMeshBaseTest
from boardfarm.exceptions import SkipTest
from opts import debug


class UbusReconnect(PrplMeshBaseTest):
    """Restart ubusd and check that the agent and the controller publish their data model again."""

    def runTest(self):
        try:
            agent = self.dev.DUT.agent_entity
            controller = self.dev.lan.controller_entity
        except AttributeError as ae:
            raise SkipTest(ae)

        self.check_reconnect(agent, "beerocks_agent", "X_PRPLWARE-COM_Agent")
        self.check_reconnect(controller, "beerocks_controller", "X_PRPLWARE-COM_Controller")

    def check_reconnect(self, entity, process, root_object):
        pid = entity.command("pidof", process).strip()
        entity.nbapi_command(root_object, "_get")

        debug(f"Restarting ubusd of {process}")
        entity.command("pkill", "-x", "ubusd")
        time.sleep(1)
        # setsid keeps ubusd alive after "docker exec" returns.
        entity.command("sh", "-c", "setsid ubusd </dev/null >/dev/null 2>&1 &")

        # amxrt reconnects 5-10 s after the disconnect. Wait until ubusd has the object instead
        # of calling the process while it registers its data model.
        timeout = 30
        try:
            entity.command("ubus", "-t", str(timeout), "wait_for", root_object)
        except subprocess.CalledProcessError as e:
            raise AssertionError(
                f"{root_object} is not available {timeout} s after the ubusd restart") from e

        # "timeout" keeps a call that never returns from hanging the whole run.
        entity.command("timeout", str(timeout), "ubus", "call", root_object, "_get")

        assert entity.command("pidof", process).strip() == pid, \
            f"{process} was restarted instead of reconnecting to ubusd"
