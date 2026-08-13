/*
 * Copyright (c) 2017 University of Padova
 *
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Author: Davide Magrin <magrinda@dei.unipd.it>
 */

#ifndef SIMPLE_END_DEVICE_LORA_PHY_H
#define SIMPLE_END_DEVICE_LORA_PHY_H

#define LORAWAN_IMPLEMENTS_SNR


#include "end-device-lora-phy.h"

namespace ns3
{
namespace lorawan
{

/**
 * @ingroup lorawan
 *
 * Class representing a simple LoRa transceiver, with an error model based
 * on receiver sensitivity and a SIR table.
 */
class SimpleEndDeviceLoraPhy : public EndDeviceLoraPhy
{
  public:
    /**
     *  Register this type.
     *  @return The object TypeId.
     */
    static TypeId GetTypeId();

    SimpleEndDeviceLoraPhy();           //!< Default constructor
    ~SimpleEndDeviceLoraPhy() override; //!< Destructor

    // Implementation of EndDeviceLoraPhy's pure virtual functions
    void StartReceive(Ptr<Packet> packet,
                      double rxPowerDbm,
                      LoraTxParameters txParams,
                      Time duration,
                      uint32_t frequencyHz) override;

    // Implementation of LoraPhy's pure virtual functions
    void EndReceive(Ptr<Packet> packet, Ptr<LoraInterferenceHelper::Event> event) override;

    // Implementation of LoraPhy's pure virtual functions
    void Send(Ptr<Packet> packet,
              LoraTxParameters txParams,
              uint32_t frequencyHz,
              double txPowerDbm) override;

    /**
     * Get the noise level of the device.
     *
     * @return The noise level [dBm].
     */
    double GetNoiseLevel() const;

    /**
     * Set the noise level of the device.
     *
     * @param noiseLevel The noise level [dBm].
     */
    void SetNoiseLevel(double noiseLevel);

    static const double snrThreshold[6]; //!< The SNR threshold vector for different SFs

  private:
    double m_noiseLevel; //!< Background noise level [dBm]

    /**
     * The event this PHY is currently locked on, or nullptr when not in RX.
     *
     * Keeping a handle on it is what makes capture of the receiver's synchronization possible: it
     * lets StartReceive compare the power of an incoming signal against the one being demodulated.
     */
    Ptr<LoraInterferenceHelper::Event> m_currentEvent;

    /**
     * The EndReceive call scheduled for m_currentEvent.
     *
     * It needs to be cancelled when a stronger signal steals the lock, otherwise the stale call
     * would switch the device back to STANDBY in the middle of the new reception.
     */
    EventId m_endRxEvent;

    /**
     * The instant at which the synchronization phase of m_currentEvent ends.
     *
     * Up to this point the receiver is still acquiring the preamble and can be captured by a
     * stronger signal. Past it, the lock is final: neither the SX127x nor the SX126x family
     * re-synchronizes on a frame arriving during the payload.
     */
    Time m_lockDeadline;

    double m_captureThresholdDb; //!< Power margin required to steal the lock [dB]

    bool m_captureEnabled; //!< Whether capture of the receiver's synchronization is modelled
};

} // namespace lorawan
} // namespace ns3

#endif /* SIMPLE_END_DEVICE_LORA_PHY_H */
