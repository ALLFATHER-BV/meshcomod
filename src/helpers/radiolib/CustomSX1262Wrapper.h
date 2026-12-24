#pragma once

#include "CustomSX1262.h"
#include "RadioLibWrappers.h"
#include "SX126xReset.h"

#ifndef USE_SX1262
#define USE_SX1262
#endif

class CustomSX1262Wrapper : public RadioLibWrapper {
  bool _dutyBoosted = false;

protected:
  int16_t armRxDutyCycle() override {
    // SPI polling wakes a sleeping radio. Opt in only when duty RX polls DIO1 directly.
#if defined(MESH_RADIO_DIO1_POLLED) && !defined(MESH_RADIO_POLLED_RX_DUTY_OK)
    return RADIOLIB_ERR_UNSUPPORTED;
#else
    auto* radio = static_cast<CustomSX1262*>(_radio);
    _dutyBoosted = radio->getRxBoostedGainMode();
    return radio->startRxDutyCycle();
#endif
  }
  int16_t stopRxDutyCycleHardware() override {
    return static_cast<CustomSX1262*>(_radio)->stopRxDutyCycle();
  }

public:
  CustomSX1262Wrapper(CustomSX1262& radio, mesh::MainBoard& board) : RadioLibWrapper(radio, board) { }

  void setParams(float freq, float bw, uint8_t sf, uint8_t cr) override {
    radioAcquire();
    if (rxDutyCycleActive()) idle();
    _rx_duty_failures = 0;
    ((CustomSX1262 *)_radio)->setFrequency(freq);
    ((CustomSX1262 *)_radio)->setSpreadingFactor(sf);
    ((CustomSX1262 *)_radio)->setBandwidth(bw);
    ((CustomSX1262 *)_radio)->setCodingRate(cr);
    updatePreamble(sf);
    PacketMillis pm = calcMaxPacketMillis(sf, bw, cr, preambleLengthForSF(sf));
    ((CustomSX1262 *)_radio)->setPreambleMillis(pm.preambleMillis);
    ((CustomSX1262 *)_radio)->setMaxPayloadMillis(pm.payloadMillis);
    radioRelease();
  }

  bool lastRxHadCRC() override {
    bool crc = true;
    ((CustomSX1262 *)_radio)->getLoRaRxHeaderInfo(NULL, &crc);
    return crc;
  }
  bool isReceivingPacket() override {
    auto* radio = static_cast<CustomSX1262*>(_radio);
    return rxDutyCycleActive() ? radio->rxDutyIrqPending() : radio->isReceiving();
  }
  float getCurrentRSSI() override {
    radioAcquire();
    auto* radio = static_cast<CustomSX1262*>(_radio);
    const float rssi = rxDutyCycleActive() ? -120 : radio->getRSSI(false);
    radioRelease();
    return rssi;
  }

  uint32_t getEstAirtimeFor(int len_bytes) override {
    radioAcquire();
    auto* radio = static_cast<CustomSX1262*>(_radio);
    const auto us = rxDutyCycleActive() ? radio->dutyCycleAirtime(len_bytes)
                                       : radio->getTimeOnAir(len_bytes);
    radioRelease();
    return us / 1000;
  }

  float packetScore(float snr, int packet_len) override {
    int sf = ((CustomSX1262 *)_radio)->spreadingFactor;
    return packetScoreInt(snr, sf, packet_len);
  }
  uint8_t getSpreadingFactor() const override { return ((CustomSX1262 *)_radio)->spreadingFactor; }
  virtual void powerOff() override {
    radioAcquire();
    if (rxDutyCycleActive()) idle();
    ((CustomSX1262 *)_radio)->sleep(false);
    radioRelease();
  }

  // See RadioLibWrapper::pollRxIfNoIrq — RX-done straight from the IRQ register.
  bool pollRxDone() override {
    auto* radio = static_cast<CustomSX1262*>(_radio);
    if (rxDutyCycleActive()) return radio->rxDutyIrqPending();
    return (radio->getIrqFlags() & RADIOLIB_SX126X_IRQ_RX_DONE) != 0;
  }
  bool supportsRxBoostedGain() const override { return true; }
  bool setRxBoostedGainMode(bool en) override {
    radioAcquire();
    if (rxDutyCycleActive()) idle();
    const bool ok = ((CustomSX1262 *)_radio)->setRxBoostedGainMode(en) == RADIOLIB_ERR_NONE;
    radioRelease();
    return ok;
  }
  bool getRxBoostedGainMode() const override {
    if (rxDutyCycleActive()) return _dutyBoosted;
    return ((CustomSX1262 *)_radio)->getRxBoostedGainMode();
  }

  void doResetAGC() override { sx126xResetAGC((SX126x *)_radio, getRxBoostedGainMode()); }
};
