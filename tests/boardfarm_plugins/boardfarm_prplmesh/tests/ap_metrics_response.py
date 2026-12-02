###############################################################
# SPDX-License-Identifier: BSD-2-Clause-Patent
# SPDX-FileCopyrightText: 2020 the prplMesh contributors (see AUTHORS.md)
# This code is subject to the terms of the BSD+Patent license.
# See LICENSE file for more details.
###############################################################

from .prplmesh_base_test import PrplMeshBaseTest
from boardfarm.exceptions import SkipTest
from capi import tlv
from opts import debug

import time
import environment as env


class ApMetricsResponse(PrplMeshBaseTest):
    '''
        Checks AP Metric Response CMDU.

        Devices used in test setup:
        STA1 - WIFI repeater
        STA2 - WIFI repeater
        AP1 - Agent1 [DUT]
        AP2 - Agent2 [LAN2]

        GW - Controller
    '''

    def wait_for_initial_metric_policy(self, controller, agent, timeout=10):
        """Wait for the automatic policy following this agent's radio M1 messages."""
        sniffer = self.dev.DUT.wired_sniffer
        message_types = self.ieee1905['eMessageType']
        basic_caps_type = self.ieee1905['eTlvTypeMap']['TLV_AP_RADIO_BASIC_CAPABILITIES']
        metric_policy_type = self.ieee1905['eTlvTypeMap']['TLV_METRIC_REPORTING_POLICY']
        radio_ids = {radio.mac for radio in agent.radios}
        deadline = time.monotonic() + timeout
        while True:
            packets = sniffer.get_cmdu_capture(
                lambda packet: (packet.eth_src, packet.eth_dst) in
                ((agent.mac, controller.mac), (controller.mac, agent.mac)))
            m1_frames = {
                item.ap_radio_identifier: packet.frame_number
                for packet in packets
                if packet.eth_src == agent.mac and packet.ieee1905_message_type ==
                message_types['AP_AUTOCONFIGURATION_WSC_MESSAGE']
                for item in packet.ieee1905_tlvs if item.tlv_type == basic_caps_type
            }
            if radio_ids and radio_ids <= m1_frames.keys():
                last_m1 = max(m1_frames[radio_id] for radio_id in radio_ids)
                policies = [
                    packet for packet in packets
                    if packet.eth_src == controller.mac and packet.frame_number > last_m1 and
                    packet.ieee1905_message_type ==
                    message_types['MULTI_AP_POLICY_CONFIG_REQUEST_MESSAGE'] and
                    any(item.tlv_type == metric_policy_type for item in packet.ieee1905_tlvs)
                ]
                if policies:
                    policy = policies[-1]
                    if any(packet.eth_src == agent.mac and
                           packet.ieee1905_message_type == message_types['ACK_MESSAGE'] and
                           packet.ieee1905_mid == policy.ieee1905_mid and
                           packet.frame_number > policy.frame_number for packet in packets):
                        return
            if time.monotonic() >= deadline:
                self.fail(f"Automatic metric reporting policy was not acknowledged by {agent.mac}")
            time.sleep(.3)

    @env.process_faults_check
    def runTest(self):
        # Locate test participants
        try:
            sta1 = self.dev.wifi
            sta2 = self.get_device_by_name('wifi2')

            controller = self.dev.lan.controller_entity

            agent1 = self.dev.DUT.agent_entity
            agent2 = self.dev.lan2.agent_entity

            vap1 = agent1.radios[0].vaps[0]
            vap2 = agent2.radios[1].vaps[0]
        except AttributeError as ae:
            raise SkipTest(ae)

        self.dev.DUT.wired_sniffer.start(self.__class__.__name__ + "-" + self.dev.DUT.name)

        self.device_reset_then_set_config()
        self.dev.DUT.wired_sniffer.checkpoint()
        self.configure_ssids(['ApMetricsResponse-1'])

        # M1-triggered policies are deferred and can overwrite the test's custom policy.
        self.wait_for_initial_metric_policy(controller, agent1)
        self.wait_for_initial_metric_policy(controller, agent2)

        sta1.wifi_connect(vap1)
        sta2.wifi_connect(vap2)

        # Set station link metrics
        # TODO make abstraction for this in Radio
        agent2.radios[1].send_bwl_event(
            "DATA STA-UPDATE-STATS {} rssi=-38,-39,-40,-41 snr=38,39,40,41 "
            "uplink=1000 downlink=800".format(sta2.mac))

        time.sleep(1)

        # Check on controller if stations have associated
        map_devices = self.get_topology()
        map_agent1 = map_devices[agent1.mac]
        map_radio1 = map_agent1.radios[agent1.radios[0].mac]
        map_vap1 = map_radio1.vaps[vap1.bssid]
        map_sta1 = map_vap1.clients[sta1.mac]
        debug("Found sta1 in topology: {}".format(map_sta1.path))
        map_agent2 = map_devices[agent2.mac]
        map_radio2 = map_agent2.radios[agent2.radios[1].mac]
        map_vap2 = map_radio2.vaps[vap2.bssid]
        map_sta2 = map_vap2.clients[sta2.mac]
        debug("Found sta2 in topology: {}".format(map_sta2.path))

        debug("Send AP Metrics query message to agent 1 expecting"
              "Traffic Stats for {}".format(sta1.mac))
        self.send_and_check_policy_config_metric_reporting(controller, agent1, True, False)
        mid = controller.dev_send_1905(agent1.mac,
                                       self.ieee1905['eMessageType']['AP_METRICS_QUERY_MESSAGE'],
                                       tlv(self.ieee1905['eTlvTypeMap']['TLV_AP_METRIC_QUERY'],
                                           "0x01 {%s}" % (vap1.bssid)))

        time.sleep(1)
        response = self.check_cmdu_type_single("AP metrics response",
                                               self.ieee1905['eMessageType']
                                               ['AP_METRICS_RESPONSE_MESSAGE'],
                                               agent1.mac,
                                               controller.mac, mid)
        debug("Check AP metrics response has AP metrics")
        ap_metrics_1 = self.check_cmdu_has_tlv_single(response,
                                                      self.ieee1905['eTlvTypeMap']['TLV_AP_METRIC'])
        if ap_metrics_1:
            if ap_metrics_1.ap_metrics_bssid != vap1.bssid:
                self.fail("AP metrics response with wrong BSSID {} instead of {}".format(
                    ap_metrics_1.ap_metrics_bssid, vap1.bssid))

        debug("Check AP metrics response has STA traffic stats")
        sta_stats_1 = self.check_cmdu_has_tlv_single(response,
                                                     self.ieee1905['eTlvTypeMap']
                                                     ['TLV_ASSOCIATED_STA_TRAFFIC_STATS'])
        if sta_stats_1:
            if sta_stats_1.assoc_sta_traffic_stats_mac_addr != sta1.mac:
                self.fail("STA traffic stats with wrong MAC {} instead of {}".format(
                    sta_stats_1.assoc_sta_traffic_stats_mac_addr, sta1.mac))

        extended_link_metrics_type = self.ieee1905['eTlvTypeMap'][
            'TLV_ASSOCIATED_STA_EXTENDED_LINK_METRICS']
        if any(tlv.tlv_type == extended_link_metrics_type for tlv in response.ieee1905_tlvs):
            self.fail("Traffic Stats policy unexpectedly added Extended Link Metrics")

        debug("Send AP Metrics query message to agent 2 expecting"
              " STA Metrics for {}".format(sta2.mac))
        self.send_and_check_policy_config_metric_reporting(controller, agent2, False, True)
        mid = controller.dev_send_1905(agent2.mac,
                                       self.ieee1905['eMessageType']['AP_METRICS_QUERY_MESSAGE'],
                                       tlv(self.ieee1905['eTlvTypeMap']['TLV_AP_METRIC_QUERY'],
                                           "0x01 {%s}" % vap2.bssid))

        time.sleep(1)
        response = self.check_cmdu_type_single("AP metrics response",
                                               self.ieee1905['eMessageType']
                                               ['AP_METRICS_RESPONSE_MESSAGE'], agent2.mac,
                                               controller.mac, mid)
        debug("Check AP Metrics Response message has AP Metrics TLV")
        ap_metrics_2 = self.check_cmdu_has_tlv_single(response,
                                                      self.ieee1905['eTlvTypeMap']['TLV_AP_METRIC'])
        if ap_metrics_2:
            if ap_metrics_2.ap_metrics_bssid != vap2.bssid:
                self.fail("AP metrics response with wrong BSSID {} instead of {}".format(
                    ap_metrics_2.ap_metrics_bssid, vap2.bssid))

        debug("Check AP metrics response has STA Link Metrics")
        sta_metrics_2 = self.check_cmdu_has_tlv_single(response,
                                                       self.ieee1905['eTlvTypeMap']
                                                       ['TLV_ASSOCIATED_STA_LINK_METRICS'])
        if sta_metrics_2:
            if sta_metrics_2.assoc_sta_link_metrics_mac_addr != sta2.mac:
                self.fail("STA metrics with wrong MAC {} instead of {}".format(
                    sta_metrics_2.assoc_sta_link_metrics_mac_addr, sta2.mac))
            if len(sta_metrics_2.bss) != 1:
                self.fail("STA metrics with multiple BSSes: {}".format(sta_metrics_2.bss))
            elif sta_metrics_2.bss[0].bssid != vap2.bssid:
                self.fail("STA metrics with wrong BSSID {} instead of {}".format(
                    sta_metrics_2.bss[0].bssid, vap2.bssid))

        debug("Check AP metrics response has STA Extended Link Metrics")
        self.check_cmdu_has_tlv_single(response, extended_link_metrics_type)

        sta1.wifi_disconnect(vap1)
        sta2.wifi_disconnect(vap2)
