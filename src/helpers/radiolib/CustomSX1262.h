#pragma once

#include <RadioLib.h>
#include "MeshCore.h"
#include "SX1262RxDutyCycle.h"

class CustomSX1262 : public SX1262 {
  uint32_t _preambleMillis = 66;
  uint32_t _maxPayloadMillis = 3934;
  uint32_t _activityAt = 0;
  bool _headerSeen = false;

  public:
    CustomSX1262(Module *mod) : SX1262(mod) { }

  #ifdef RP2040_PLATFORM
    bool std_init(SPIClassRP2040* spi = NULL)
  #else
    bool std_init(SPIClass* spi = NULL)
  #endif
    {
  #ifdef SX126X_DIO3_TCXO_VOLTAGE
      float tcxo = SX126X_DIO3_TCXO_VOLTAGE;
  #else
      float tcxo = 1.6f;
  #endif

  #ifdef LORA_CR
      uint8_t cr = LORA_CR;
  #else
      uint8_t cr = 5;
  #endif

  #ifdef SX126X_USE_REGULATOR_LDO
      constexpr bool useRegulatorLDO = SX126X_USE_REGULATOR_LDO;
  #else
      constexpr bool useRegulatorLDO = false;
  #endif

      MESH_DEBUG_PRINTLN("SX1262 regulator requested: %s", useRegulatorLDO ? "LDO" : "DC-DC");

  #if defined(P_LORA_SCLK)
    #ifdef NRF52_PLATFORM
      if (spi) { spi->setPins(P_LORA_MISO, P_LORA_SCLK, P_LORA_MOSI); spi->begin(); }
    #elif defined(RP2040_PLATFORM)
      if (spi) {
        spi->setMISO(P_LORA_MISO);
        //spi->setCS(P_LORA_NSS); // Setting CS results in freeze
        spi->setSCK(P_LORA_SCLK);
        spi->setMOSI(P_LORA_MOSI);
        spi->begin();
      }
    #else
      if (spi) spi->begin(P_LORA_SCLK, P_LORA_MISO, P_LORA_MOSI);
    #endif
  #endif
      int status = begin(LORA_FREQ, LORA_BW, LORA_SF, cr, RADIOLIB_SX126X_SYNC_WORD_PRIVATE, LORA_TX_POWER, 16, tcxo, useRegulatorLDO);
      // if radio init fails with -707/-706, try again with tcxo voltage set to 0.0f
      if (status == RADIOLIB_ERR_SPI_CMD_FAILED || status == RADIOLIB_ERR_SPI_CMD_INVALID) {
        MESH_DEBUG_PRINTLN("SX1262 init failed with error %d, retrying with TCXO at 0.0V", status);
        tcxo = 0.0f;
        status = begin(LORA_FREQ, LORA_BW, LORA_SF, cr, RADIOLIB_SX126X_SYNC_WORD_PRIVATE, LORA_TX_POWER, 16, tcxo, useRegulatorLDO);
      }
      if (status != RADIOLIB_ERR_NONE) {
        Serial.print("ERROR: radio init failed: ");
        Serial.println(status);
        return false;  // fail
      }
    
      setCRC(1);
  
  #ifdef SX126X_CURRENT_LIMIT
      setCurrentLimit(SX126X_CURRENT_LIMIT);
  #endif
  #ifdef SX126X_DIO2_AS_RF_SWITCH
      setDio2AsRfSwitch(SX126X_DIO2_AS_RF_SWITCH);
  #endif
  #ifdef SX126X_RX_BOOSTED_GAIN
      setRxBoostedGainMode(SX126X_RX_BOOSTED_GAIN);
  #endif
  #if defined(SX126X_RXEN) || defined(SX126X_TXEN)
    #ifndef SX126X_RXEN
      #define SX126X_RXEN RADIOLIB_NC
    #endif
    #ifndef SX126X_TXEN
      #define SX126X_TXEN RADIOLIB_NC
    #endif
      setRfSwitchPins(SX126X_RXEN, SX126X_TXEN);
  #endif 

  // for improved RX with Heltec v4
  #ifdef SX126X_REGISTER_PATCH
    uint8_t r_data = 0;
    readRegister(0x8B5, &r_data, 1);
    r_data |= 0x01;
    writeRegister(0x8B5, &r_data, 1);
  #endif

      MESH_DEBUG_PRINTLN("SX1262 status=0x%02X device_errors=0x%04X", getStatus(), getDeviceErrors());

      return true;  // success
    }

    RadioLibTime_t dutyCycleAirtime(size_t len) {
      // Adapted from RadioLib 7.8.1 (MIT, Copyright (c) 2018 Jan Gromeš).
      // Avoid GET_PACKET_TYPE while the modem sleeps.
      DataRate_t rate{};
      rate.lora.spreadingFactor = spreadingFactor;
      rate.lora.bandwidth = bandwidthKhz;
      rate.lora.codingRate = codingRate;
      if (codingRate < 5) rate.lora.codingRate += 4;
      else if (codingRate == 7) rate.lora.codingRate = 8;

      PacketConfig_t packet{};
      packet.lora.preambleLength = preambleLengthLoRa;
      packet.lora.crcEnabled = crcTypeLoRa;
      packet.lora.implicitHeader = headerType == RADIOLIB_SX126X_LORA_HEADER_IMPLICIT;
      packet.lora.ldrOptimize = ldrOptimize;
      return calculateTimeOnAir(RADIOLIB_MODEM_LORA, rate, packet, len);
    }

    int16_t startRxDutyCycle() {
      SX1262RxDutyCycle window{};
      if (!sx1262RxDutyCycle(spreadingFactor, bandwidthKhz, tcxoDelay + 1000, window))
        return RADIOLIB_ERR_INVALID_SLEEP_PERIOD;

#ifdef SX126X_REGISTER_PATCH
      // RadioLib resets the retention list to RX gain alone on every gain change.
      const uint8_t retain[] = {2, 0x08, 0xAC, 0x08, 0xB5};
      const int16_t status = writeRegister(RADIOLIB_SX126X_REG_RX_GAIN_RETENTION_0,
                                           retain, sizeof(retain));
      RADIOLIB_ASSERT(status);
#endif
      constexpr auto flags = RADIOLIB_IRQ_RX_DEFAULT_FLAGS | (1UL << RADIOLIB_IRQ_PREAMBLE_DETECTED);
      constexpr auto mask = (1UL << RADIOLIB_IRQ_RX_DONE) | (1UL << RADIOLIB_IRQ_TIMEOUT) |
                            (1UL << RADIOLIB_IRQ_CRC_ERR) | (1UL << RADIOLIB_IRQ_HEADER_ERR);
      const int16_t err = startReceiveDutyCycle(window.rx_us, window.sleep_us, flags, mask);
      if (err == RADIOLIB_ERR_NONE) mod->setRfSwitchState(Module::MODE_RX);
      return err;
    }

    int16_t stopRxDutyCycle() {
      int16_t err = standby();
      RADIOLIB_ASSERT(err);

      // Stop an outstanding post-preamble RTC timer before normal RX or TX.
      uint8_t rtc_stop = 0;
      err = writeRegister(RADIOLIB_SX126X_REG_RTC_CTRL, &rtc_stop, 1);
      RADIOLIB_ASSERT(err);
      uint8_t event_mask = 0;
      err = readRegister(RADIOLIB_SX126X_REG_EVENT_MASK, &event_mask, 1);
      RADIOLIB_ASSERT(err);
      event_mask |= 0x02;
      return writeRegister(RADIOLIB_SX126X_REG_EVENT_MASK, &event_mask, 1);
    }

    bool rxDutyIrqPending() const {
      return mod->hal->digitalRead(mod->getIrq()) != 0;
    }

    bool isReceiving() {
      // 1.16 behaviour, restored: report only. The 1.17 rewrite ran its own
      // timers and CLEARED the receive IRQ flags (preamble/header/sync-word).
      // On a board whose DIO1 reaches no host GPIO -- the T-Display P4 wires it
      // to an I2C expander -- polling those flags is the only way a packet is
      // ever noticed, so wiping them made the radio permanently deaf: it could
      // transmit, but nothing was ever received (wadamesh#253). Boards with a
      // real DIO1 line were unaffected because their ISR had already latched
      // RX_DONE before anything cleared it.
      uint32_t irq = getIrqFlags();
      return (irq & RADIOLIB_SX126X_IRQ_HEADER_VALID) || (irq & RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED);
    }

    void setPreambleMillis(uint32_t preambleMillis) {
      _preambleMillis = preambleMillis;
      MESH_DEBUG_PRINTLN("Set _preambleMillis=%u", _preambleMillis);
    }
    void setMaxPayloadMillis(uint32_t payloadMillis) {
      _maxPayloadMillis = payloadMillis;
      MESH_DEBUG_PRINTLN("Set _maxPayloadMillis=%u", _maxPayloadMillis);
    }

    bool getRxBoostedGainMode() {
      uint8_t rxGain = 0;
      readRegister(RADIOLIB_SX126X_REG_RX_GAIN, &rxGain, 1);
      return (rxGain == RADIOLIB_SX126X_RX_GAIN_BOOSTED);
    }
};