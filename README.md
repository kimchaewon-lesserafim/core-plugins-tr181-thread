# TR181 Thread service

# Thread datamodel

This services implements the Thread TR-181 datamodel, as specified in https://usp-data-models.broadband-forum.org/tr-181-2-19-0-usp.html#D.Device:2.Device.Thread.
This datamodel is accessible over USP.

## Thread border router

This service manages the OpenThread border router process when the appropriate hardware is available (dongle or internal chip).
The datamodel is populated based on the data OTBR provides.

## Topology

This service keeps track of the Thread network device topology and makes it visible in the datamodel.

## Usage

### Creating a Thread network

To connect to a Thread network (attaching to an existing one, or creating a new one), the following procedure must be executed:

* Combine all the parameters necessary to uniquely describe a Thread network into hex string which each parameter encoded as a TLV.
  This is called the Dataset
  * See this description and example for creating a thread dataset:  https://github.com/openthread/openthread/blob/main/src/cli/README_DATASET.md
  * On any thread device (including within this container) a dataset can be created using the ot-ctl command line utility, and the hex string describing it can be retrieved using `ot-ctl dataset active -x`
* set the dataset using Device.Thread.MLE.{i}.setActiveDataset()
* Enable the wpan0 interface using Device.Thread.Radio.{i}.Enable=true (already Enabled by default)
* Enable the Thread radio using Device.Thread.MLE.{i}.Enable=true
  * if this command is executed without first enabling the radio, the radio will be enabled automatically.

Note that due to current limitations within OTBR, it is impossible to relaunch OTBR into all of these intermediate states, eg wpan0 interface up, but thread radio off.
When relaunching the otbr-agent process, that thread radio will be automatically enabled.

