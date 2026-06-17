# LoRaWAN SNR Implementation - API Changes

This document describes the API changes introduced to support the Signal-to-Noise Ratio (SNR) metric in the LoRaWAN ns-3 module.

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
