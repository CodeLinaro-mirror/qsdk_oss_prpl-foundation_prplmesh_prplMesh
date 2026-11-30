///////////////////////////////////////
// AUTO GENERATED FILE - DO NOT EDIT //
///////////////////////////////////////

/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <tlvf/wfa_map/tlvAkmSuiteCapabilities.h>
#include <tlvf/tlvflogging.h>

using namespace wfa_map;

tlvAkmSuiteCapabilities::tlvAkmSuiteCapabilities(uint8_t* buff, size_t buff_len, bool parse) :
    BaseClass(buff, buff_len, parse) {
    m_init_succeeded = init();
}
tlvAkmSuiteCapabilities::tlvAkmSuiteCapabilities(std::shared_ptr<BaseClass> base, bool parse) :
BaseClass(base->getBuffPtr(), base->getBuffRemainingBytes(), parse){
    m_init_succeeded = init();
}
tlvAkmSuiteCapabilities::~tlvAkmSuiteCapabilities() {
}
const eTlvTypeMap& tlvAkmSuiteCapabilities::type() {
    return (const eTlvTypeMap&)(*m_type);
}

const uint16_t& tlvAkmSuiteCapabilities::length() {
    return (const uint16_t&)(*m_length);
}

uint8_t& tlvAkmSuiteCapabilities::number_of_bh_bss_akm_suite_selectors() {
    return (uint8_t&)(*m_number_of_bh_bss_akm_suite_selectors);
}

std::tuple<bool, cBssAkmSuiteSelector&> tlvAkmSuiteCapabilities::backhaul_bss_akm_suite_selectors(size_t idx) {
    bool ret_success = ( (m_backhaul_bss_akm_suite_selectors_idx__ > 0) && (m_backhaul_bss_akm_suite_selectors_idx__ > idx) );
    size_t ret_idx = ret_success ? idx : 0;
    if (!ret_success) {
        TLVF_LOG(ERROR) << "Requested index is greater than the number of available entries";
    }
    return std::forward_as_tuple(ret_success, *(m_backhaul_bss_akm_suite_selectors_vector[ret_idx]));
}

std::shared_ptr<cBssAkmSuiteSelector> tlvAkmSuiteCapabilities::create_backhaul_bss_akm_suite_selectors() {
    if (m_lock_order_counter__ > 0) {
        TLVF_LOG(ERROR) << "Out of order allocation for variable length list backhaul_bss_akm_suite_selectors, abort!";
        return nullptr;
    }
    size_t len = cBssAkmSuiteSelector::get_initial_size();
    if (m_lock_allocation__) {
        TLVF_LOG(ERROR) << "Can't create new element before adding the previous one";
        return nullptr;
    }
    if (getBuffRemainingBytes() < len) {
        TLVF_LOG(ERROR) << "Not enough available space on buffer";
        return nullptr;
    }
    m_lock_order_counter__ = 0;
    m_lock_allocation__ = true;
    uint8_t *src = (uint8_t *)m_backhaul_bss_akm_suite_selectors;
    if (m_backhaul_bss_akm_suite_selectors_idx__ > 0) {
        src = (uint8_t *)m_backhaul_bss_akm_suite_selectors_vector[m_backhaul_bss_akm_suite_selectors_idx__ - 1]->getBuffPtr();
    }
    if (!m_parse__) {
        uint8_t *dst = src + len;
        size_t move_length = getBuffRemainingBytes(src) - len;
        std::copy_n(src, move_length, dst);
    }
    m_number_of_fh_bss_akm_suite_selectors = (uint8_t *)((uint8_t *)(m_number_of_fh_bss_akm_suite_selectors) + len);
    m_fronthaul_bss_akm_suite_selectors = (cBssAkmSuiteSelector *)((uint8_t *)(m_fronthaul_bss_akm_suite_selectors) + len);
    return std::make_shared<cBssAkmSuiteSelector>(src, getBuffRemainingBytes(src), m_parse__);
}

bool tlvAkmSuiteCapabilities::add_backhaul_bss_akm_suite_selectors(std::shared_ptr<cBssAkmSuiteSelector> ptr) {
    if (ptr == nullptr) {
        TLVF_LOG(ERROR) << "Received entry is nullptr";
        return false;
    }
    if (m_lock_allocation__ == false) {
        TLVF_LOG(ERROR) << "No call to create_backhaul_bss_akm_suite_selectors was called before add_backhaul_bss_akm_suite_selectors";
        return false;
    }
    uint8_t *src = (uint8_t *)m_backhaul_bss_akm_suite_selectors;
    if (m_backhaul_bss_akm_suite_selectors_idx__ > 0) {
        src = (uint8_t *)m_backhaul_bss_akm_suite_selectors_vector[m_backhaul_bss_akm_suite_selectors_idx__ - 1]->getBuffPtr();
    }
    if (ptr->getStartBuffPtr() != src) {
        TLVF_LOG(ERROR) << "Received entry pointer is different than expected (expecting the same pointer returned from add method)";
        return false;
    }
    if (ptr->getLen() > getBuffRemainingBytes(ptr->getStartBuffPtr())) {;
        TLVF_LOG(ERROR) << "Not enough available space on buffer";
        return false;
    }
    m_backhaul_bss_akm_suite_selectors_idx__++;
    if (!m_parse__) { (*m_number_of_bh_bss_akm_suite_selectors)++; }
    size_t len = ptr->getLen();
    m_number_of_fh_bss_akm_suite_selectors = (uint8_t *)((uint8_t *)(m_number_of_fh_bss_akm_suite_selectors) + len - ptr->get_initial_size());
    m_fronthaul_bss_akm_suite_selectors = (cBssAkmSuiteSelector *)((uint8_t *)(m_fronthaul_bss_akm_suite_selectors) + len - ptr->get_initial_size());
    m_backhaul_bss_akm_suite_selectors_vector.push_back(ptr);
    if (!buffPtrIncrementSafe(len)) {
        LOG(ERROR) << "buffPtrIncrementSafe(" << std::dec << len << ") Failed!";
        return false;
    }
    if(!m_parse__ && m_length){ (*m_length) += len; }
    m_lock_allocation__ = false;
    return true;
}

uint8_t& tlvAkmSuiteCapabilities::number_of_fh_bss_akm_suite_selectors() {
    return (uint8_t&)(*m_number_of_fh_bss_akm_suite_selectors);
}

std::tuple<bool, cBssAkmSuiteSelector&> tlvAkmSuiteCapabilities::fronthaul_bss_akm_suite_selectors(size_t idx) {
    bool ret_success = ( (m_fronthaul_bss_akm_suite_selectors_idx__ > 0) && (m_fronthaul_bss_akm_suite_selectors_idx__ > idx) );
    size_t ret_idx = ret_success ? idx : 0;
    if (!ret_success) {
        TLVF_LOG(ERROR) << "Requested index is greater than the number of available entries";
    }
    return std::forward_as_tuple(ret_success, *(m_fronthaul_bss_akm_suite_selectors_vector[ret_idx]));
}

std::shared_ptr<cBssAkmSuiteSelector> tlvAkmSuiteCapabilities::create_fronthaul_bss_akm_suite_selectors() {
    if (m_lock_order_counter__ > 1) {
        TLVF_LOG(ERROR) << "Out of order allocation for variable length list fronthaul_bss_akm_suite_selectors, abort!";
        return nullptr;
    }
    size_t len = cBssAkmSuiteSelector::get_initial_size();
    if (m_lock_allocation__) {
        TLVF_LOG(ERROR) << "Can't create new element before adding the previous one";
        return nullptr;
    }
    if (getBuffRemainingBytes() < len) {
        TLVF_LOG(ERROR) << "Not enough available space on buffer";
        return nullptr;
    }
    m_lock_order_counter__ = 1;
    m_lock_allocation__ = true;
    uint8_t *src = (uint8_t *)m_fronthaul_bss_akm_suite_selectors;
    if (m_fronthaul_bss_akm_suite_selectors_idx__ > 0) {
        src = (uint8_t *)m_fronthaul_bss_akm_suite_selectors_vector[m_fronthaul_bss_akm_suite_selectors_idx__ - 1]->getBuffPtr();
    }
    if (!m_parse__) {
        uint8_t *dst = src + len;
        size_t move_length = getBuffRemainingBytes(src) - len;
        std::copy_n(src, move_length, dst);
    }
    return std::make_shared<cBssAkmSuiteSelector>(src, getBuffRemainingBytes(src), m_parse__);
}

bool tlvAkmSuiteCapabilities::add_fronthaul_bss_akm_suite_selectors(std::shared_ptr<cBssAkmSuiteSelector> ptr) {
    if (ptr == nullptr) {
        TLVF_LOG(ERROR) << "Received entry is nullptr";
        return false;
    }
    if (m_lock_allocation__ == false) {
        TLVF_LOG(ERROR) << "No call to create_fronthaul_bss_akm_suite_selectors was called before add_fronthaul_bss_akm_suite_selectors";
        return false;
    }
    uint8_t *src = (uint8_t *)m_fronthaul_bss_akm_suite_selectors;
    if (m_fronthaul_bss_akm_suite_selectors_idx__ > 0) {
        src = (uint8_t *)m_fronthaul_bss_akm_suite_selectors_vector[m_fronthaul_bss_akm_suite_selectors_idx__ - 1]->getBuffPtr();
    }
    if (ptr->getStartBuffPtr() != src) {
        TLVF_LOG(ERROR) << "Received entry pointer is different than expected (expecting the same pointer returned from add method)";
        return false;
    }
    if (ptr->getLen() > getBuffRemainingBytes(ptr->getStartBuffPtr())) {;
        TLVF_LOG(ERROR) << "Not enough available space on buffer";
        return false;
    }
    m_fronthaul_bss_akm_suite_selectors_idx__++;
    if (!m_parse__) { (*m_number_of_fh_bss_akm_suite_selectors)++; }
    size_t len = ptr->getLen();
    m_fronthaul_bss_akm_suite_selectors_vector.push_back(ptr);
    if (!buffPtrIncrementSafe(len)) {
        LOG(ERROR) << "buffPtrIncrementSafe(" << std::dec << len << ") Failed!";
        return false;
    }
    if(!m_parse__ && m_length){ (*m_length) += len; }
    m_lock_allocation__ = false;
    return true;
}

void tlvAkmSuiteCapabilities::class_swap()
{
    tlvf_swap(16, reinterpret_cast<uint8_t*>(m_length));
    for (size_t i = 0; i < m_backhaul_bss_akm_suite_selectors_idx__; i++){
        std::get<1>(backhaul_bss_akm_suite_selectors(i)).class_swap();
    }
    for (size_t i = 0; i < m_fronthaul_bss_akm_suite_selectors_idx__; i++){
        std::get<1>(fronthaul_bss_akm_suite_selectors(i)).class_swap();
    }
}

bool tlvAkmSuiteCapabilities::finalize()
{
    if (m_parse__) {
        TLVF_LOG(DEBUG) << "finalize() called but m_parse__ is set";
        return true;
    }
    if (m_finalized__) {
        TLVF_LOG(DEBUG) << "finalize() called for already finalized class";
        return true;
    }
    if (!isPostInitSucceeded()) {
        TLVF_LOG(ERROR) << "post init check failed";
        return false;
    }
    if (m_inner__) {
        if (!m_inner__->finalize()) {
            TLVF_LOG(ERROR) << "m_inner__->finalize() failed";
            return false;
        }
        auto tailroom = m_inner__->getMessageBuffLength() - m_inner__->getMessageLength();
        m_buff_ptr__ -= tailroom;
        *m_length -= tailroom;
    }
    class_swap();
    m_finalized__ = true;
    return true;
}

size_t tlvAkmSuiteCapabilities::get_initial_size()
{
    size_t class_size = 0;
    class_size += sizeof(eTlvTypeMap); // type
    class_size += sizeof(uint16_t); // length
    class_size += sizeof(uint8_t); // number_of_bh_bss_akm_suite_selectors
    class_size += sizeof(uint8_t); // number_of_fh_bss_akm_suite_selectors
    return class_size;
}

bool tlvAkmSuiteCapabilities::init()
{
    if (getBuffRemainingBytes() < get_initial_size()) {
        TLVF_LOG(ERROR) << "Not enough available space on buffer. Class init failed";
        return false;
    }
    m_type = reinterpret_cast<eTlvTypeMap*>(m_buff_ptr__);
    if (!m_parse__) *m_type = eTlvTypeMap::TLV_AKM_SUITE_CAPABILITIES;
    if (!buffPtrIncrementSafe(sizeof(eTlvTypeMap))) {
        LOG(ERROR) << "buffPtrIncrementSafe(" << std::dec << sizeof(eTlvTypeMap) << ") Failed!";
        return false;
    }
    m_length = reinterpret_cast<uint16_t*>(m_buff_ptr__);
    if (!m_parse__) *m_length = 0;
    if (!buffPtrIncrementSafe(sizeof(uint16_t))) {
        LOG(ERROR) << "buffPtrIncrementSafe(" << std::dec << sizeof(uint16_t) << ") Failed!";
        return false;
    }
    m_number_of_bh_bss_akm_suite_selectors = reinterpret_cast<uint8_t*>(m_buff_ptr__);
    if (!m_parse__) *m_number_of_bh_bss_akm_suite_selectors = 0;
    if (!buffPtrIncrementSafe(sizeof(uint8_t))) {
        LOG(ERROR) << "buffPtrIncrementSafe(" << std::dec << sizeof(uint8_t) << ") Failed!";
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(uint8_t); }
    m_backhaul_bss_akm_suite_selectors = reinterpret_cast<cBssAkmSuiteSelector*>(m_buff_ptr__);
    uint8_t number_of_bh_bss_akm_suite_selectors = *m_number_of_bh_bss_akm_suite_selectors;
    m_backhaul_bss_akm_suite_selectors_idx__ = 0;
    for (size_t i = 0; i < number_of_bh_bss_akm_suite_selectors; i++) {
        auto backhaul_bss_akm_suite_selectors = create_backhaul_bss_akm_suite_selectors();
        if (!backhaul_bss_akm_suite_selectors || !backhaul_bss_akm_suite_selectors->isInitialized()) {
            TLVF_LOG(ERROR) << "create_backhaul_bss_akm_suite_selectors() failed";
            return false;
        }
        if (!add_backhaul_bss_akm_suite_selectors(backhaul_bss_akm_suite_selectors)) {
            TLVF_LOG(ERROR) << "add_backhaul_bss_akm_suite_selectors() failed";
            return false;
        }
        // swap back since backhaul_bss_akm_suite_selectors will be swapped as part of the whole class swap
        backhaul_bss_akm_suite_selectors->class_swap();
    }
    m_number_of_fh_bss_akm_suite_selectors = reinterpret_cast<uint8_t*>(m_buff_ptr__);
    if (!m_parse__) *m_number_of_fh_bss_akm_suite_selectors = 0;
    if (!buffPtrIncrementSafe(sizeof(uint8_t))) {
        LOG(ERROR) << "buffPtrIncrementSafe(" << std::dec << sizeof(uint8_t) << ") Failed!";
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(uint8_t); }
    m_fronthaul_bss_akm_suite_selectors = reinterpret_cast<cBssAkmSuiteSelector*>(m_buff_ptr__);
    uint8_t number_of_fh_bss_akm_suite_selectors = *m_number_of_fh_bss_akm_suite_selectors;
    m_fronthaul_bss_akm_suite_selectors_idx__ = 0;
    for (size_t i = 0; i < number_of_fh_bss_akm_suite_selectors; i++) {
        auto fronthaul_bss_akm_suite_selectors = create_fronthaul_bss_akm_suite_selectors();
        if (!fronthaul_bss_akm_suite_selectors || !fronthaul_bss_akm_suite_selectors->isInitialized()) {
            TLVF_LOG(ERROR) << "create_fronthaul_bss_akm_suite_selectors() failed";
            return false;
        }
        if (!add_fronthaul_bss_akm_suite_selectors(fronthaul_bss_akm_suite_selectors)) {
            TLVF_LOG(ERROR) << "add_fronthaul_bss_akm_suite_selectors() failed";
            return false;
        }
        // swap back since fronthaul_bss_akm_suite_selectors will be swapped as part of the whole class swap
        fronthaul_bss_akm_suite_selectors->class_swap();
    }
    if (m_parse__) { class_swap(); }
    if (m_parse__) {
        if (*m_type != eTlvTypeMap::TLV_AKM_SUITE_CAPABILITIES) {
            TLVF_LOG(ERROR) << "TLV type mismatch. Expected value: " << int(eTlvTypeMap::TLV_AKM_SUITE_CAPABILITIES) << ", received value: " << int(*m_type);
            return false;
        }
    }
    return true;
}

cBssAkmSuiteSelector::cBssAkmSuiteSelector(uint8_t* buff, size_t buff_len, bool parse) :
    BaseClass(buff, buff_len, parse) {
    m_init_succeeded = init();
}
cBssAkmSuiteSelector::cBssAkmSuiteSelector(std::shared_ptr<BaseClass> base, bool parse) :
BaseClass(base->getBuffPtr(), base->getBuffRemainingBytes(), parse){
    m_init_succeeded = init();
}
cBssAkmSuiteSelector::~cBssAkmSuiteSelector() {
}
sVendorOUI& cBssAkmSuiteSelector::oui() {
    return (sVendorOUI&)(*m_oui);
}

uint8_t& cBssAkmSuiteSelector::akm_suite_type() {
    return (uint8_t&)(*m_akm_suite_type);
}

void cBssAkmSuiteSelector::class_swap()
{
    m_oui->struct_swap();
}

bool cBssAkmSuiteSelector::finalize()
{
    if (m_parse__) {
        TLVF_LOG(DEBUG) << "finalize() called but m_parse__ is set";
        return true;
    }
    if (m_finalized__) {
        TLVF_LOG(DEBUG) << "finalize() called for already finalized class";
        return true;
    }
    if (!isPostInitSucceeded()) {
        TLVF_LOG(ERROR) << "post init check failed";
        return false;
    }
    if (m_inner__) {
        if (!m_inner__->finalize()) {
            TLVF_LOG(ERROR) << "m_inner__->finalize() failed";
            return false;
        }
        auto tailroom = m_inner__->getMessageBuffLength() - m_inner__->getMessageLength();
        m_buff_ptr__ -= tailroom;
    }
    class_swap();
    m_finalized__ = true;
    return true;
}

size_t cBssAkmSuiteSelector::get_initial_size()
{
    size_t class_size = 0;
    class_size += sizeof(sVendorOUI); // oui
    class_size += sizeof(uint8_t); // akm_suite_type
    return class_size;
}

bool cBssAkmSuiteSelector::init()
{
    if (getBuffRemainingBytes() < get_initial_size()) {
        TLVF_LOG(ERROR) << "Not enough available space on buffer. Class init failed";
        return false;
    }
    m_oui = reinterpret_cast<sVendorOUI*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(sVendorOUI))) {
        LOG(ERROR) << "buffPtrIncrementSafe(" << std::dec << sizeof(sVendorOUI) << ") Failed!";
        return false;
    }
    if (!m_parse__) { m_oui->struct_init(); }
    m_akm_suite_type = reinterpret_cast<uint8_t*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(uint8_t))) {
        LOG(ERROR) << "buffPtrIncrementSafe(" << std::dec << sizeof(uint8_t) << ") Failed!";
        return false;
    }
    if (m_parse__) { class_swap(); }
    return true;
}


