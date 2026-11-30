// SPDX-License-Identifier: Apache-2.0
// AudioToolbox Opus decoder for the `Opus` host API (host/opus.h) on macOS and
// iOS: an AVAudioConverter from 48 kHz Opus to interleaved 16-bit PCM. Each
// decode() call hands the converter one batch and tells it no more data is
// available *yet*, so the converter keeps its state for the next batch.
#if defined(__APPLE__)

#import <AVFoundation/AVFoundation.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <utility>

#include "host/opus.h"

__asm__(".linker_option \"-framework\", \"AVFoundation\"");
__asm__(".linker_option \"-framework\", \"AudioToolbox\"");

@interface GeaOpusDecoder : NSObject
@property(nonatomic, strong) AVAudioConverter *converter;
@property(nonatomic, strong) AVAudioFormat *input;
@property(nonatomic, strong) AVAudioFormat *output;
@end

@implementation GeaOpusDecoder

- (instancetype)initWithRate:(int)rate channels:(int)channels {
  if ((self = [super init])) {
    AudioStreamBasicDescription description = {};
    description.mSampleRate = 48000;
    description.mFormatID = kAudioFormatOpus;
    description.mFramesPerPacket = 960;
    description.mChannelsPerFrame = static_cast<UInt32>(channels);
    _input = [[AVAudioFormat alloc] initWithStreamDescription:&description];
    _output = [[AVAudioFormat alloc] initWithCommonFormat:AVAudioPCMFormatInt16
                                               sampleRate:rate
                                                 channels:static_cast<AVAudioChannelCount>(channels)
                                              interleaved:YES];
    _converter = _input && _output ? [[AVAudioConverter alloc] initFromFormat:_input toFormat:_output] : nil;
    if (!_converter) return nil;
  }
  return self;
}

- (std::vector<std::uint8_t>)decode:(const std::vector<std::uint8_t> &)packets {
  std::vector<std::pair<std::size_t, std::size_t>> spans;
  std::size_t largest = 1;
  for (std::size_t offset = 0; offset + 2 <= packets.size();) {
    const std::size_t length = packets[offset] | (packets[offset + 1] << 8);
    offset += 2;
    if (offset + length > packets.size()) break;
    spans.emplace_back(offset, length);
    largest = std::max(largest, length);
    offset += length;
  }
  if (spans.empty()) return {};

  AVAudioCompressedBuffer *buffer = [[AVAudioCompressedBuffer alloc] initWithFormat:self.input
                                                                     packetCapacity:(AVAudioPacketCount)spans.size()
                                                                  maximumPacketSize:(NSInteger)largest];
  std::size_t written = 0;
  for (std::size_t index = 0; index < spans.size(); index++) {
    std::memcpy(static_cast<std::uint8_t *>(buffer.data) + written, packets.data() + spans[index].first,
                spans[index].second);
    buffer.packetDescriptions[index].mStartOffset = (SInt64)written;
    buffer.packetDescriptions[index].mVariableFramesInPacket = 0;
    buffer.packetDescriptions[index].mDataByteSize = (UInt32)spans[index].second;
    written += spans[index].second;
  }
  buffer.packetCount = (AVAudioPacketCount)spans.size();
  buffer.byteLength = (UInt32)written;

  std::vector<std::uint8_t> pcm;
  const std::size_t frameBytes = 2 * self.output.channelCount;
  AVAudioPCMBuffer *chunk = [[AVAudioPCMBuffer alloc] initWithPCMFormat:self.output frameCapacity:16384];
  __block BOOL given = NO;
  while (true) {
    chunk.frameLength = 0;
    NSError *error = nil;
    const AVAudioConverterOutputStatus status =
        [self.converter convertToBuffer:chunk
                                  error:&error
                     withInputFromBlock:^AVAudioBuffer *(AVAudioPacketCount, AVAudioConverterInputStatus *state) {
                       if (given) {
                         *state = AVAudioConverterInputStatus_NoDataNow;
                         return nil;
                       }
                       given = YES;
                       *state = AVAudioConverterInputStatus_HaveData;
                       return buffer;
                     }];
    if (error) return pcm;
    if (chunk.frameLength > 0) {
      const auto *samples = reinterpret_cast<const std::uint8_t *>(chunk.int16ChannelData[0]);
      pcm.insert(pcm.end(), samples, samples + chunk.frameLength * frameBytes);
    }
    if (status != AVAudioConverterOutputStatus_HaveData) return pcm;
  }
}

@end

namespace gea::host::opus_platform {
namespace {

std::map<int, GeaOpusDecoder *> &decoders() {
  static std::map<int, GeaOpusDecoder *> instances;
  return instances;
}

}  // namespace

bool supported() { return true; }

int createDecoder(int sampleRate, int channels) {
  static int next = 0;
  GeaOpusDecoder *decoder = [[GeaOpusDecoder alloc] initWithRate:sampleRate channels:channels];
  if (!decoder) return 0;
  decoders()[++next] = decoder;
  return next;
}

std::vector<std::uint8_t> decode(int decoder, const std::vector<std::uint8_t> &packets) {
  auto found = decoders().find(decoder);
  if (found == decoders().end()) return {};
  return [found->second decode:packets];
}

void destroyDecoder(int decoder) { decoders().erase(decoder); }

}  // namespace gea::host::opus_platform

#endif
