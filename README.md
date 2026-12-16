# ESP32 solar charge controller

An ESP32 adjusts the duty cycle of a DC–DC buck converter to track the maximum power point of a solar panel. The project combines a MATLAB/Simulink study with a working 3 W prototype.

[ESP32 sketch](SolarMPPT/SolarMPPT.ino) · [Simulink model](solarL1.slx) · [Simulation waveforms](images/simulation-waveforms.jpeg)

![ESP32 prototype with a solar panel, sensing modules, relays and fan](images/prototype.png)

*Prototype photograph with the bench background retouched.*

## Why the simulation and hardware differ

The Simulink model studies a solar array capable of delivering kilowatts. We did not have access to an array capable of generating that much power, so we built the prototype with an available **3 W solar panel**. This let us test the sensing and duty-cycle adjustments with a small fan as the load.

The two setups use different panel, battery and load configurations. Their operating voltages, currents and duty cycles therefore differ. The bench test demonstrates the controller at a smaller scale. It cannot establish how efficiently the simulated system would operate at full power.

## Simulink model

![Solar array, buck converter, battery, load and P&O feedback loop in Simulink](images/simulink.png)

The model uses two parallel strings of three solar blocks, a buck converter and a 48 V nominal battery. The controller reads panel voltage and current, calculates power and adjusts the PWM duty cycle.

### Simulation results

[![Simulink waveforms showing solar current, solar voltage, battery and load voltage, battery current, duty cycle and solar power](images/simulation-waveforms.jpeg)](images/simulation-waveforms.jpeg)

The duty cycle rises from about 10% to 37% during the first 0.27 seconds. The battery and load voltage settles near 47 V. The solar power trace extends to roughly 2.6 kW at the upper edge of its switching ripple. That value is an instantaneous peak, not an average.

## Hardware test

The panel is rated at 3 W, with an open-circuit voltage of 10.8 V and a short-circuit current of 0.35 A. Its rated maximum power point is 9 V at 0.34 A.

Three ESP32 Serial Monitor readings from the outdoor fan test are shown below.

| Duty | Panel voltage | Panel current | Panel power | Fan voltage | Fan current | Fan power |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 64% | 8.13 V | 34.0 mA | 276 mW | 7.20 V | 33.8 mA | 244 mW |
| 65% | 8.12 V | 34.1 mA | 277 mW | 7.19 V | 33.4 mA | 240 mW |
| 68% | 8.09 V | 34.5 mA | 279 mW | 7.18 V | 36.4 mA | 261 mW |

The 3 W specification describes the panel under rated conditions. Irradiance was not recorded during the test, so the available maximum power at that moment is unknown. These samples alone cannot establish MPPT accuracy or conversion efficiency.

## Firmware

The ESP32 uses INA219 sensors to monitor the panel, load and battery. The perturb and observe (P&O) algorithm compares panel power with the previous reading. When power falls, it reverses the direction of the next duty adjustment.

| ESP32 setting | Value |
| --- | ---: |
| PWM frequency | 20 kHz |
| PWM resolution | 10 bits |
| MPPT update interval | 300 ms |
| Duty step | 1 percentage point |
| Normal duty range | 20–70% |

## Open the project

- **Simulation** — Open [solarL1.slx](solarL1.slx) in MATLAB with Simulink and Simscape Electrical. Run the model and open the scopes to inspect the signals.
- **Firmware** — Open [SolarMPPT.ino](SolarMPPT/SolarMPPT.ino) in Arduino IDE with ESP32 board support, Wire and the Adafruit INA219 library. The sketch has not been independently compiled or tested on the board.
