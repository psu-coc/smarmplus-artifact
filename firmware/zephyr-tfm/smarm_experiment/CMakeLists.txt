#
# Copyright (c) 2024
#
# SPDX-License-Identifier: Apache-2.0
#

cmake_minimum_required(VERSION 3.20.0)

if(NOT DTC_OVERLAY_FILE)
  set(DTC_OVERLAY_FILE
      ${CMAKE_CURRENT_LIST_DIR}/smarm_experiment.overlay CACHE FILEPATH
      "SMARM workload GPIO overlay" FORCE)
endif()

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})

get_target_property(TFM_BINARY_DIR tfm TFM_BINARY_DIR)
configure_file(
  ${CMAKE_CURRENT_LIST_DIR}/smarm_partition/tfm_manifest_list.yaml.in
  ${CMAKE_CURRENT_BINARY_DIR}/smarm_partition/tfm_manifest_list.yaml
)

set(SMARM_TFM_MCUBOOT_IMAGE_NUMBER 2 CACHE STRING
    "TF-M image model for the research NS256 layout")
set(SMARM_TFM_FLASH_S_PARTITION_SIZE 0x2c000 CACHE STRING
    "Secure slot size for the research NS256 layout")
set(SMARM_TFM_FLASH_NS_PARTITION_SIZE 0x40000 CACHE STRING
    "Non-secure slot size for the research NS256 layout")

# ZEPHYR_PORTING_SPEC.md section 3 flags (FreeRTOS 6380be7 names).
set(ATTEST_NS_256K_REGION 1 CACHE STRING
    "Attest the 256 KiB Non-Secure image at 0x08040000 (only supported region)")
set(ATTEST_SHUFFLE_MODE 0 CACHE STRING
    "Shuffle mode: 0=original, 1=prng, 2=fpe")
set(ATTEST_BLOCK_SIZE 1024 CACHE STRING
    "Attestation block size in bytes: 64..4096, multiple of 32, divides 256 KiB")
set(ATTEST_DMA_GUARD 1 CACHE STRING
    "Abort attestation if any DMA1/DMA2 channel is enabled inside the IRQ-off window")
set(ATTEST_AUTH_NEG_TEST 0 CACHE STRING
    "Run the AuthReq negative suite before the rounds (validation image only)")
set(TARGET_FREQ_HZ 1000 CACHE STRING
    "AuthReq FAR harness NormalTask frequency: 10, 100, or 1000 Hz")
set(SMARM_NS256_LAYOUT_VERIFIED ${ATTEST_NS_256K_REGION} CACHE STRING
    "Select the NS256 TF-M flash layout (S 0x2C000 / NS 0x40000)")

foreach(legacy SMARM_VALIDATED_MODE SMARM_VALIDATED_BLOCK_SIZE
               SMARM_VALIDATED_RUNTIME_ENABLE)
  if(DEFINED ${legacy})
    message(FATAL_ERROR "${legacy} was replaced by ATTEST_SHUFFLE_MODE / "
                        "ATTEST_BLOCK_SIZE (AuthReq port)")
  endif()
endforeach()

set_property(TARGET zephyr_property_target
  APPEND PROPERTY TFM_CMAKE_OPTIONS
 -DTFM_EXTRA_MANIFEST_LIST_FILES=${CMAKE_CURRENT_BINARY_DIR}/smarm_partition/tfm_manifest_list.yaml
 -DTFM_EXTRA_PARTITION_PATHS=${CMAKE_CURRENT_LIST_DIR}/smarm_partition
 -DMCUBOOT_IMAGE_NUMBER=${SMARM_TFM_MCUBOOT_IMAGE_NUMBER}
 -DFLASH_S_PARTITION_SIZE=${SMARM_TFM_FLASH_S_PARTITION_SIZE}
 -DFLASH_NS_PARTITION_SIZE=${SMARM_TFM_FLASH_NS_PARTITION_SIZE}
 -DATTEST_NS_256K_REGION=${ATTEST_NS_256K_REGION}
 -DATTEST_SHUFFLE_MODE=${ATTEST_SHUFFLE_MODE}
 -DATTEST_BLOCK_SIZE=${ATTEST_BLOCK_SIZE}
 -DATTEST_DMA_GUARD=${ATTEST_DMA_GUARD}
 -DSMARM_NS256_LAYOUT_VERIFIED=${SMARM_NS256_LAYOUT_VERIFIED}
)

project(smarm_experiment)

set(SMARM_RT_WORKLOAD_ENABLE 0 CACHE STRING
    "Build/select the FreeRTOS-aligned Sonar/Wheel workload")
set(SMARM_RT_PROFILE 1 CACHE STRING
    "RT profile: 1=10Hz10Hz, 2=Wheel100, 3=Wheel1000")
set(SMARM_RT_DMR_FORMAL 0 CACHE STRING
    "Enable the existing fixed Formal DMR ledger")
set(SMARM_RT_ATTEST_ENABLE 0 CACHE STRING
    "Enable the FreeRTOS-aligned concurrent Original attestation thread")
set(SMARM_FAR_ENABLE 0 CACHE STRING
    "Enable the standalone FreeRTOS-aligned Gate 2 FAR harness")
set(SMARM_FAR_TARGET_HZ 1000 CACHE STRING
    "Gate 2 dummy NormalTask frequency: 10, 100, or 1000 Hz")
set(SMARM_GATE1_ENABLE 0 CACHE STRING
    "Enable isolated Gate 1 NS256 runtime harness")
set(SMARM_MT1000_ENABLE 0 CACHE STRING
    "Enable the Sonar + Wheel + AuthReq PHASE3 formal DMR harness")
set(SMARM_MT_HZ 1000 CACHE STRING
    "DMR sensor rate: 10, 100, or 1000 (wall depends on SMARM_MT_WHEEL_ONLY)")
set(SMARM_MT_NO_ATTEST 0 CACHE STRING
    "1 = sensor DMR only (no-att baseline); 0 = concurrent AuthReq attest task")
set(SMARM_MT_WHEEL_ONLY 0 CACHE STRING
    "1 = Speed Sensor (Wheel) alone; 0 = concurrent Sonar + Wheel")

target_sources(app PRIVATE
  src/main.c
  src/smarm_partition.c
  src/rt_workload.c
  src/far_workload.c
  src/mt_dmr_workload.c
  crypto/aes/aes.c
  crypto/hmac-sha256/hmac-sha256.c
)

if(SMARM_GATE1_ENABLE)
  target_sources(app PRIVATE src/gate1_runtime.c)
endif()

target_include_directories(app PRIVATE
  $<TARGET_PROPERTY:tfm,TFM_BINARY_DIR>/api_ns/interface/include
  ${CMAKE_CURRENT_LIST_DIR}/crypto
  ${CMAKE_CURRENT_LIST_DIR}/crypto/aes
  ${CMAKE_CURRENT_LIST_DIR}/crypto/hmac-sha256
)

target_compile_definitions(app
    PRIVATE
      TFM_PARTITION_SMARM_PARTITION
      SMARM_RT_WORKLOAD_ENABLE=${SMARM_RT_WORKLOAD_ENABLE}
      SMARM_RT_PROFILE=${SMARM_RT_PROFILE}
      SMARM_RT_DMR_FORMAL=${SMARM_RT_DMR_FORMAL}
      SMARM_RT_ATTEST_ENABLE=${SMARM_RT_ATTEST_ENABLE}
      SMARM_FAR_ENABLE=${SMARM_FAR_ENABLE}
      SMARM_FAR_TARGET_HZ=${SMARM_FAR_TARGET_HZ}
      SMARM_GATE1_ENABLE=${SMARM_GATE1_ENABLE}
      SMARM_MT1000_ENABLE=${SMARM_MT1000_ENABLE}
      SMARM_MT_HZ=${SMARM_MT_HZ}
      SMARM_MT_NO_ATTEST=${SMARM_MT_NO_ATTEST}
      SMARM_MT_WHEEL_ONLY=${SMARM_MT_WHEEL_ONLY}
      ATTEST_NS_256K_REGION=${ATTEST_NS_256K_REGION}
      ATTEST_SHUFFLE_MODE=${ATTEST_SHUFFLE_MODE}
      ATTEST_BLOCK_SIZE=${ATTEST_BLOCK_SIZE}U
      ATTEST_DMA_GUARD=${ATTEST_DMA_GUARD}
      ATTEST_AUTH_NEG_TEST=${ATTEST_AUTH_NEG_TEST}
      TARGET_FREQ_HZ=${TARGET_FREQ_HZ}
      SMARM_NS256_LAYOUT_VERIFIED=${SMARM_NS256_LAYOUT_VERIFIED}
)
