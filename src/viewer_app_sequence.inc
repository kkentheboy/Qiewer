// PR01 ViewerApp physical split: private implementation fragment.
// Included inside class ViewerApp; this file is not an independent translation unit.

// PR01_MOVED: SequencePlaying
    bool SequencePlaying() const noexcept {
        return SequenceActive() && sequenceSession_.Playing();
    }

// PR01_MOVED: EmbeddedAnimationFrameStartMs
    std::uint64_t EmbeddedAnimationFrameStartMs(size_t index) const noexcept {
        if (!SequenceUsesEmbeddedAnimation() || sequenceSession_.AnimationTimelineState().frameEndMs.empty()) return 0u;
        if (index == 0u) return 0u;
        const size_t previous = std::min(index - 1u, sequenceSession_.AnimationTimelineState().frameEndMs.size() - 1u);
        return sequenceSession_.AnimationTimelineState().frameEndMs[previous];
    }

// PR01_MOVED: SameSequenceFrames
    bool SameSequenceFrames(
        const std::vector<std::wstring>& left,
        const std::vector<std::wstring>& right) const {
        if (left.size() != right.size()) return false;
        for (size_t index = 0; index < left.size(); ++index) {
            if (!SamePath(left[index], right[index])) return false;
        }
        return true;
    }
