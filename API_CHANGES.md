# LoRaWAN - API Changes

This document describes the API changes introduced on top of the upstream LoRaWAN ns-3 module: first the Signal-to-Noise Ratio (SNR) metric, then capture of the receiver's synchronization.

## Macro Definitions
- `LORAWAN_IMPLEMENTS_SNR`: This preprocessor macro is defined in `ns3/simple-end-device-lora-phy.h`. Your simulation script can use `#ifdef LORAWAN_IMPLEMENTS_SNR` to determine if the installed ns-3 LoRaWAN module supports the new SNR features.

## SimpleEndDeviceLoraPhy
- **New Attribute**: `NoiseLevel` (Type: `DoubleValue`, Default: `-140.0` dBm). 
  This attribute represents the background noise floor of the end device. The node computes the SNR for an incoming packet as `snr = rxPowerDbm - NoiseLevel`. 
  *Configuration Example*:
  ```cpp
  Config::SetDefault("ns3::SimpleEndDeviceLoraPhy::NoiseLevel", DoubleValue(-135.0));
  ```
  Or using a helper:
  ```cpp
  phyHelper.Set("NoiseLevel", DoubleValue(-135.0));
  ```

- **New Methods**:
  - `double GetNoiseLevel() const;`
  - `void SetNoiseLevel(double noiseLevel);`

- **Behavioral Changes**:
  The decision to lock onto a packet in `StartReceive` is now based on the calculated SNR rather than the raw RSSI and sensitivity. The required SNR threshold depends on the incoming Spreading Factor (SF):
  - SF7: -7.5 dB
  - SF8: -10.0 dB
  - SF9: -12.5 dB
  - SF10: -15.0 dB
  - SF11: -17.5 dB
  - SF12: -20.0 dB

## LoraTag
The `LoraTag` structure, which is attached to every successfully received packet to carry PHY information to upper layers, has been updated.

- **New Property**: The tag now contains the calculated SNR.
- **New Methods**:
  - `double GetSnr() const;`
  - `void SetSnr(double snr);`
  
  *Usage Example* (in a MAC layer or application callback):
  ```cpp
  LoraTag tag;
  if (packet->PeekPacketTag(tag)) {
      double snr = tag.GetSnr();
      // Use SNR for your evaluation...
  }
  ```

# Capture Effect

An end device's receiver can now be captured by a stronger signal arriving while it is still acquiring the preamble of the packet it locked on. This is the mechanism that decides *which* packet gets demodulated, and is distinct from the pre-existing SIR check in `LoraInterferenceHelper::IsDestroyedByInterference`, which decides whether an already-locked packet survives interference and is unchanged.

## Breaking: `LoraPhy::StartReceive`

The `uint8_t sf` parameter has been replaced by `LoraTxParameters txParams`, because a receiver needs the preamble length and bandwidth to know how long the synchronization phase of an incoming packet lasts.

```cpp
// Before
virtual void StartReceive(Ptr<Packet> packet, double rxPowerDbm, uint8_t sf,
                          Time duration, uint32_t frequencyHz) = 0;
// After
virtual void StartReceive(Ptr<Packet> packet, double rxPowerDbm, LoraTxParameters txParams,
                          Time duration, uint32_t frequencyHz) = 0;
```

Any class deriving from `LoraPhy`, `EndDeviceLoraPhy` or `GatewayLoraPhy` must be updated; the spreading factor is available as `txParams.sf`.

## Breaking: `LoraChannelParameters`

The `uint8_t sf` member has likewise been replaced by `LoraTxParameters txParams`. As a consequence, `ns3/lora-channel.h` now includes `lora-phy.h` instead of forward-declaring it.

## New: `LoraPhy::GetPreambleTime`

```cpp
static Time GetPreambleTime(LoraTxParameters txParams);
```

Returns `(nPreamble + 4.25) * GetTSym(txParams)`, i.e. the preamble upchirps, the two sync word symbols and the 2.25 downchirps used for fine synchronization. `GetOnAirTime` now uses it, so the formula has a single definition.

## SimpleEndDeviceLoraPhy

- **New Attribute**: `CaptureEffectEnabled` (Type: `BooleanValue`, Default: `true`).
  Set it to `false` to restore the previous first-come first-served locking behaviour, which is useful for A/B runs.

- **New Attribute**: `CaptureThreshold` (Type: `DoubleValue`, Default: `6.0` dB).
  How much stronger an incoming signal must be than the one being synchronized on in order to capture the receiver. The default matches the co-SF diagonal of the Goursaud isolation matrix, so the synchronization rule is consistent with the SIR rule.

  *Configuration Example*:
  ```cpp
  Config::SetDefault("ns3::SimpleEndDeviceLoraPhy::CaptureEffectEnabled", BooleanValue(false));
  Config::SetDefault("ns3::SimpleEndDeviceLoraPhy::CaptureThreshold", DoubleValue(3.0));
  ```

- **Behavioral Change**: a packet arriving while the PHY is in the `RX` state used to be dropped unconditionally. It is now allowed to capture the receiver, provided all of the following hold: capture is enabled, the current packet's preamble is still being acquired, the incoming packet is on the frequency and spreading factor the device is listening for, its SNR is above the threshold for that spreading factor, and it is at least `CaptureThreshold` dB stronger than the packet being synchronized on. Otherwise the packet is dropped exactly as before.

  A failed capture attempt is deliberately silent: it does **not** fire `LostPacketBecauseWrongFrequency`, `LostPacketBecauseWrongSpreadingFactor` or `LostPacketBecauseUnderSensitivity`. Such a packet was already being dropped for the same reason before this change, namely that the device was in `RX`, so reporting it would inflate those counters relative to the behaviour existing simulations were written against. The only new trace source that can fire is `LostPacketBecauseCapture`.

## EndDeviceLoraPhy

- **New Trace Source**: `LostPacketBecauseCapture` (signature `ns3::Packet::TracedCallback`, i.e. `Ptr<const Packet>, uint32_t`).
  Fired for the packet that was **abandoned** when a stronger signal captured the receiver, not for the one that stole the lock. Packets lost this way are also reported to the MAC through the existing `RxFailedCallback`.
