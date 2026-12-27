// Compares src/sdrplay_abi.h with SDRplay's own headers. Compile only: g++ -fsyntax-only -I<sdrplay inc> test/abi_check.cpp
#include "../src/sdrplay_abi.h"
#include <cstddef>
#include <sdrplay_api.h>
#define SAME(a, am, b, bm) static_assert(offsetof(a, am) == offsetof(b, bm), #am)
using namespace sdrplay;
static_assert(sizeof(Device) == sizeof(sdrplay_api_DeviceT) && sizeof(StreamParams) == sizeof(sdrplay_api_StreamCbParamsT));
static_assert(sizeof(EventParams) == sizeof(sdrplay_api_EventParamsT) && sizeof(Callbacks) == sizeof(sdrplay_api_CallbackFnsT));
static_assert(sizeof(ErrorInfo) == sizeof(sdrplay_api_ErrorInfoT) && sizeof(DeviceParams) == sizeof(sdrplay_api_DeviceParamsT));
SAME(Device, hwVer, sdrplay_api_DeviceT, hwVer);
SAME(Device, tuner, sdrplay_api_DeviceT, tuner);
SAME(Device, dev, sdrplay_api_DeviceT, dev);
SAME(DevParams, fsFreq.fsHz, sdrplay_api_DevParamsT, fsFreq.fsHz);
SAME(DevParams, mode, sdrplay_api_DevParamsT, mode);
SAME(DevParams, rsp1a.rfNotchEnable, sdrplay_api_DevParamsT, rsp1aParams.rfNotchEnable);
SAME(DevParams, rsp1a.rfDabNotchEnable, sdrplay_api_DevParamsT, rsp1aParams.rfDabNotchEnable);
SAME(ChannelParams, tuner.gain.gRdB, sdrplay_api_RxChannelParamsT, tunerParams.gain.gRdB);
SAME(ChannelParams, tuner.gain.LNAstate, sdrplay_api_RxChannelParamsT, tunerParams.gain.LNAstate);
SAME(ChannelParams, tuner.gain.curr, sdrplay_api_RxChannelParamsT, tunerParams.gain.gainVals.curr);
SAME(ChannelParams, tuner.rfFreq.rfHz, sdrplay_api_RxChannelParamsT, tunerParams.rfFreq.rfHz);
SAME(ChannelParams, tuner.dcOffset.refreshRateTime, sdrplay_api_RxChannelParamsT, tunerParams.dcOffsetTuner.refreshRateTime);
SAME(ChannelParams, ctrl.decimation.enable, sdrplay_api_RxChannelParamsT, ctrlParams.decimation.enable);
SAME(ChannelParams, ctrl.agc.enable, sdrplay_api_RxChannelParamsT, ctrlParams.agc.enable);
SAME(ChannelParams, ctrl.agc.setPoint_dBfs, sdrplay_api_RxChannelParamsT, ctrlParams.agc.setPoint_dBfs);
SAME(ChannelParams, ctrl.agc.syncUpdate, sdrplay_api_RxChannelParamsT, ctrlParams.agc.syncUpdate);
SAME(ChannelParams, ctrl.adsbMode, sdrplay_api_RxChannelParamsT, ctrlParams.adsbMode);
static_assert(UpdFreq == uint32_t(sdrplay_api_Update_Tuner_Frf) && UpdGain == uint32_t(sdrplay_api_Update_Tuner_Gr) && UpdBw == uint32_t(sdrplay_api_Update_Tuner_BwType));
static_assert(UpdAgc == uint32_t(sdrplay_api_Update_Ctrl_Agc) && UpdOverloadAck == uint32_t(sdrplay_api_Update_Ctrl_OverloadMsgAck));
static_assert(UpdRfNotch == uint32_t(sdrplay_api_Update_Rsp1a_RfNotchControl) && UpdDabNotch == uint32_t(sdrplay_api_Update_Rsp1a_RfDabNotchControl));
static_assert(EvGain == sdrplay_api_GainChange && EvOverload == sdrplay_api_PowerOverloadChange && EvRemoved == sdrplay_api_DeviceRemoved && EvFailure == sdrplay_api_DeviceFailure);
