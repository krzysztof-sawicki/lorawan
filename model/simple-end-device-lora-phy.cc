/*
 * Copyright (c) 2017 University of Padova
 *
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Author: Davide Magrin <magrinda@dei.unipd.it>
 */

#include "simple-end-device-lora-phy.h"

#include "lora-channel.h"
#include "lora-tag.h"

#include "ns3/boolean.h"
#include "ns3/double.h"
#include "ns3/node.h"
#include "ns3/simulator.h"

namespace ns3
{
namespace lorawan
{

NS_LOG_COMPONENT_DEFINE("SimpleEndDeviceLoraPhy");

NS_OBJECT_ENSURE_REGISTERED(SimpleEndDeviceLoraPhy);

TypeId
SimpleEndDeviceLoraPhy::GetTypeId()
{
    static TypeId tid =
        TypeId("ns3::SimpleEndDeviceLoraPhy")
            .SetParent<EndDeviceLoraPhy>()
            .SetGroupName("lorawan")
            .AddConstructor<SimpleEndDeviceLoraPhy>()
            .AddAttribute("NoiseLevel",
                          "The background noise level [dBm]",
                          DoubleValue(-140.0),
                          MakeDoubleAccessor(&SimpleEndDeviceLoraPhy::m_noiseLevel),
                          MakeDoubleChecker<double>())
            .AddAttribute("CaptureEffectEnabled",
                          "Whether a stronger signal can capture the receiver's synchronization "
                          "while the preamble of another packet is still being acquired",
                          BooleanValue(true),
                          MakeBooleanAccessor(&SimpleEndDeviceLoraPhy::m_captureEnabled),
                          MakeBooleanChecker())
            .AddAttribute("CaptureThreshold",
                          "How much stronger [dB] an incoming signal must be than the one being "
                          "synchronized on in order to capture the receiver",
                          DoubleValue(6.0),
                          MakeDoubleAccessor(&SimpleEndDeviceLoraPhy::m_captureThresholdDb),
                          MakeDoubleChecker<double>());

    return tid;
}

// Initialize the device with some common settings.
// These will then be changed by helpers.
SimpleEndDeviceLoraPhy::SimpleEndDeviceLoraPhy()
{
}

SimpleEndDeviceLoraPhy::~SimpleEndDeviceLoraPhy()
{
}

const double SimpleEndDeviceLoraPhy::snrThreshold[6] = {-7.5, -10.0, -12.5, -15.0, -17.5, -20.0};

double
SimpleEndDeviceLoraPhy::GetNoiseLevel() const
{
    return m_noiseLevel;
}

void
SimpleEndDeviceLoraPhy::SetNoiseLevel(double noiseLevel)
{
    m_noiseLevel = noiseLevel;
}

void
SimpleEndDeviceLoraPhy::Send(Ptr<Packet> packet,
                             LoraTxParameters txParams,
                             uint32_t frequencyHz,
                             double txPowerDbm)
{
    NS_LOG_FUNCTION(this << packet << txParams << frequencyHz << txPowerDbm);

    NS_LOG_INFO("Current state: " << m_state);

    // We must be either in STANDBY or SLEEP mode to send a packet
    if (m_state != State::STANDBY && m_state != State::SLEEP)
    {
        NS_LOG_INFO("Cannot send because device is currently not in STANDBY or SLEEP mode");
        return;
    }

    // Compute the duration of the transmission
    Time duration = GetOnAirTime(packet, txParams);

    // We can send the packet: switch to the TX state
    SwitchToTx(txPowerDbm);

    // Tag the packet with information about its Spreading Factor
    LoraTag tag;
    packet->RemovePacketTag(tag);
    tag.SetSpreadingFactor(txParams.sf);
    packet->AddPacketTag(tag);

    // Send the packet over the channel
    NS_LOG_INFO("Sending the packet in the channel");
    m_channel->Send(this, packet, txPowerDbm, txParams, duration, frequencyHz);

    // Schedule a call to signal the transmission end.
    Simulator::Schedule(duration, &SimpleEndDeviceLoraPhy::TxFinished, this, packet);

    // Call the trace source
    if (m_device)
    {
        m_startSending(packet, m_device->GetNode()->GetId());
    }
    else
    {
        m_startSending(packet, 0);
    }
}

void
SimpleEndDeviceLoraPhy::StartReceive(Ptr<Packet> packet,
                                     double rxPowerDbm,
                                     LoraTxParameters txParams,
                                     Time duration,
                                     uint32_t frequencyHz)
{
    NS_LOG_FUNCTION(this << packet << rxPowerDbm << txParams << duration << frequencyHz);

    uint8_t sf = txParams.sf;

    // Notify the LoraInterferenceHelper of the impinging signal, and remember
    // the event it creates. This will be used then to correctly handle the end
    // of reception event.
    //
    // We need to do this regardless of our state or frequency, since these could
    // change (and making the interference relevant) while the interference is
    // still incoming.

    Ptr<LoraInterferenceHelper::Event> event;
    event = m_interference.Add(duration, rxPowerDbm, sf, packet, frequencyHz);

    // Switch on the current PHY state
    switch (m_state)
    {
    // In the SLEEP, TX and RX cases we cannot receive the packet: we only add
    // it to the list of interferers and do not schedule an EndReceive event for
    // it.
    case State::SLEEP: {
        NS_LOG_INFO("Dropping packet because device is in SLEEP state");
        break;
    }
    case State::TX: {
        NS_LOG_INFO("Dropping packet because device is in TX state");
        break;
    }
    // If we are already receiving, an incoming packet can still steal our lock, but only for as
    // long as we are acquiring the preamble of the packet we are synchronized on. Once
    // synchronization is over, the lock is final: neither the SX127x nor the SX126x family
    // re-synchronizes on a frame that arrives during the payload.
    case State::RX: {
        if (!m_captureEnabled || !m_currentEvent || Now() >= m_lockDeadline)
        {
            NS_LOG_INFO("Dropping packet because device is already in RX state");
            break;
        }

        // None of the checks below fires a trace source. A packet that fails them is dropped for
        // the very reason it was dropped before capture was modelled, namely that we are already
        // in RX, so reporting it as lost to frequency, spreading factor or sensitivity would
        // inflate those counters with respect to the behaviour simulations were written against.

        // The receiver can only synchronize on what it is demodulating for: a signal on another
        // frequency or spreading factor interferes, but can never capture us.
        if (!IsOnFrequency(frequencyHz))
        {
            NS_LOG_INFO("Packet cannot capture the receiver because it's on frequency "
                        << frequencyHz << " Hz and we are listening at " << m_frequencyHz << " Hz");

            break;
        }

        if (sf != m_sf)
        {
            NS_LOG_INFO("Packet cannot capture the receiver because it's using SF"
                        << unsigned(sf) << ", while we are listening for SF" << unsigned(m_sf));

            break;
        }

        // The capturing packet must be detectable in its own right, just like in STANDBY
        double snrThresholdRequired = snrThreshold[unsigned(sf) - 7];
        double snr = rxPowerDbm - m_noiseLevel;

        if (snr < snrThresholdRequired)
        {
            NS_LOG_INFO("Packet cannot capture the receiver because its SNR is "
                        << snr << " dB, under the threshold of " << snrThresholdRequired << " dB");

            break;
        }

        // Unlike the interference check performed at the end of reception, which compares energies
        // accumulated over the overlap, synchronization is won or lost on instantaneous power.
        double margin = rxPowerDbm - m_currentEvent->GetRxPowerdBm();

        if (margin < m_captureThresholdDb)
        {
            NS_LOG_INFO("Packet cannot capture the receiver because it is only "
                        << margin << " dB stronger than the one being synchronized on, under the "
                        << "threshold of " << m_captureThresholdDb << " dB");

            break;
        }

        // The incoming packet captures the receiver: give up on the current one. Note that its
        // event stays registered in the LoraInterferenceHelper, so it keeps interfering with the
        // packet we are about to lock on.
        NS_LOG_INFO("Packet captured the receiver, being " << margin << " dB stronger than the "
                                                           << "packet we were synchronizing on");

        Simulator::Cancel(m_endRxEvent);

        Ptr<Packet> abandoned = m_currentEvent->GetPacket();
        m_phyRxEndTrace(abandoned);

        if (m_device)
        {
            m_capturedPacket(abandoned, m_device->GetNode()->GetId());
        }
        else
        {
            m_capturedPacket(abandoned, 0);
        }

        // If there is one, perform the callback to inform the upper layer of the lost packet
        if (!m_rxFailedCallback.IsNull())
        {
            m_rxFailedCallback(abandoned);
        }

        // We stay in RX: SwitchToRx asserts we are in STANDBY, and an RX to RX transition would
        // report a state change that the device does not actually go through.
        m_currentEvent = event;
        m_lockDeadline = Now() + GetPreambleTime(txParams);
        m_endRxEvent = Simulator::Schedule(duration, &LoraPhy::EndReceive, this, packet, event);

        m_phyRxBeginTrace(packet);

        break;
    }
    // If we are in STANDBY mode, we can potentially lock on the currently
    // incoming transmission
    case State::STANDBY: {
        // There are a series of properties the packet needs to respect in order
        // for us to be able to lock on it:
        // - It's on frequency we are listening on
        // - It uses the spreading factor we are configured to look for
        // - Its receive power is above the device sensitivity for that spreading factor

        // Flag to signal whether we can receive the packet or not
        bool canLockOnPacket = true;

        // Save needed SNR
        double snrThresholdRequired = snrThreshold[unsigned(sf) - 7];
        double snr = rxPowerDbm - m_noiseLevel;

        // Check frequency
        //////////////////
        if (!IsOnFrequency(frequencyHz))
        {
            NS_LOG_INFO("Packet lost because it's on frequency "
                        << frequencyHz << " Hz and we are listening at " << m_frequencyHz << " Hz");

            // Fire the trace source for this event.
            if (m_device)
            {
                m_wrongFrequency(packet, m_device->GetNode()->GetId());
            }
            else
            {
                m_wrongFrequency(packet, 0);
            }

            canLockOnPacket = false;
        }

        // Check Spreading Factor
        /////////////////////////
        if (sf != m_sf)
        {
            NS_LOG_INFO("Packet lost because it's using SF"
                        << unsigned(sf) << ", while we are listening for SF" << unsigned(m_sf));

            // Fire the trace source for this event.
            if (m_device)
            {
                m_wrongSf(packet, m_device->GetNode()->GetId());
            }
            else
            {
                m_wrongSf(packet, 0);
            }

            canLockOnPacket = false;
        }

        // Check SNR
        ////////////
        if (snr < snrThresholdRequired)
        {
            NS_LOG_INFO("Dropping packet reception of packet with sf = "
                        << unsigned(sf) << " because SNR is " << snr 
                        << " dB, under the threshold of " << snrThresholdRequired
                        << " dB");

            // Fire the trace source for this event.
            if (m_device)
            {
                m_underSensitivity(packet, m_device->GetNode()->GetId());
            }
            else
            {
                m_underSensitivity(packet, 0);
            }

            canLockOnPacket = false;
        }

        // Check if one of the above failed
        ///////////////////////////////////
        if (canLockOnPacket)
        {
            // Switch to RX state
            // EndReceive will handle the switch back to STANDBY state
            SwitchToRx();

            // Remember what we locked on, and until when a stronger signal could still steal the
            // lock from us: that is for as long as we are acquiring this packet's preamble.
            m_currentEvent = event;
            m_lockDeadline = Now() + GetPreambleTime(txParams);

            // Schedule the end of the reception of the packet
            NS_LOG_INFO("Scheduling reception of a packet. End in " << duration.As(Time::S));

            m_endRxEvent = Simulator::Schedule(duration, &LoraPhy::EndReceive, this, packet, event);

            // Fire the beginning of reception trace source
            m_phyRxBeginTrace(packet);
        }
    }
    }
}

void
SimpleEndDeviceLoraPhy::EndReceive(Ptr<Packet> packet, Ptr<LoraInterferenceHelper::Event> event)
{
    NS_LOG_FUNCTION(this << packet << event);

    // Guard against a stale call for an event we gave up on: capture cancels the scheduled
    // EndReceive, so this should not happen, but acting on it would corrupt the ongoing reception.
    if (m_currentEvent != event)
    {
        NS_LOG_INFO("Ignoring EndReceive of a packet we are no longer locked on");
        return;
    }

    m_currentEvent = nullptr;
    m_endRxEvent = EventId();

    // Automatically switch to Standby in either case
    SwitchToStandby();

    // Fire the trace source
    m_phyRxEndTrace(packet);

    // Call the LoraInterferenceHelper to determine whether there was destructive
    // interference on this event.
    bool packetDestroyed = m_interference.IsDestroyedByInterference(event);

    // Fire the trace source if packet was destroyed
    if (packetDestroyed)
    {
        NS_LOG_INFO("Packet destroyed by interference");

        if (m_device)
        {
            m_interferedPacket(packet, m_device->GetNode()->GetId());
        }
        else
        {
            m_interferedPacket(packet, 0);
        }

        // If there is one, perform the callback to inform the upper layer of the
        // lost packet
        if (!m_rxFailedCallback.IsNull())
        {
            m_rxFailedCallback(packet);
        }
    }
    else
    {
        NS_LOG_INFO("Packet received correctly");

        if (m_device)
        {
            m_successfullyReceivedPacket(packet, m_device->GetNode()->GetId());
        }
        else
        {
            m_successfullyReceivedPacket(packet, 0);
        }

        // If there is one, perform the callback to inform the upper layer
        if (!m_rxOkCallback.IsNull())
        {
            LoraTag tag;
            packet->RemovePacketTag(tag);
            tag.SetReceivePower(event->GetRxPowerdBm());
            tag.SetSnr(event->GetRxPowerdBm() - m_noiseLevel);
            tag.SetFrequency(event->GetFrequency());
            packet->AddPacketTag(tag);
            m_rxOkCallback(packet);
        }
    }
}

} // namespace lorawan
} // namespace ns3
