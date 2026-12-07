#pragma once

#include <cstdint>

#include "spu/exec.hpp"

// The 31 SPU channels (ref: channels.tsv; behaviour: CBEA v1.02 chapter 9).
namespace spu {

class ChannelUnit final : public ChannelInterface {
 public:
  explicit ChannelUnit(CycleEventStream* events = nullptr, std::uint8_t spe_id = 0)
      : events_(events), spe_(spe_id) {}

  std::uint32_t count(const SPEState& spe, unsigned channel) const override;
  ChannelStatus read(SPEState& spe, unsigned channel, std::uint32_t& value) override;
  ChannelStatus write(SPEState& spe, unsigned channel, std::uint32_t value) override;

 private:
  void warn_illegal(unsigned channel, std::uint32_t value, bool write) const;

  CycleEventStream* events_;
  std::uint8_t spe_;
};

}  // namespace spu
