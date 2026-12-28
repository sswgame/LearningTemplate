/**
 * @file ProfileKey.h
 * @brief 프로파일 구간 이름 상수와, 여러 화면이 함께 읽는 카운터 묶음입니다. 읽는 쪽(HUD · 에디터 창)이 프로파일러 서비스 헤더 없이 보게 따로 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    class FrameProfilerSubsystem;

    /**
     * @class ProfileKey
     * @brief 쓰는 곳(`SW_PROFILE_SCOPE` · `SW_PROFILE_COUNT`)과 다른 파일의 읽는 곳(HUD · 에디터 창)이 함께 보는 구간 이름입니다.
     * @details 이름을 글자로 두 번 적으면 오타가 컴파일을 지나고, 읽는 쪽은 조용히 0 을 본다. 읽는 함수는 이 형식만 받고 이름은 아래 상수로만 만든다
     *          (언리얼 `DECLARE_CYCLE_STAT` 이 선언 하나로 stat 을 쓰고 읽게 하는 자리). 한 파일 안에서만 쓰는 이름은 글자 그대로 둔다.
     */
    class ProfileKey
    {
    public:
        constexpr explicit ProfileKey( const utf8* pName )
            : _pName{ pName }
        {
        }
        constexpr const utf8* c_str() const { return _pName; }

        static const ProfileKey kGameFrame;
        static const ProfileKey kRenderFrame;
        static const ProfileKey kGPUFrame;
        static const ProfileKey kDrawIndirectCalls;
        static const ProfileKey kDrawGPUBatchCount;
        static const ProfileKey kGraphTransitions;
        static const ProfileKey kCanvasQuads;
        static const ProfileKey kTextureStreamingTextures;
        static const ProfileKey kTextureStreamingBelowWanted;
        static const ProfileKey kTextureStreamingMissingMips;
        static const ProfileKey kTextureStreamingResidentBytes;
        static const ProfileKey kTextureStreamingPoolBytes;
        static const ProfileKey kTextureStreamingBytesInFlight;
        static const ProfileKey kTextureUploadWaiting;
        static const ProfileKey kObjectsSpawned;
        static const ProfileKey kObjectsDestroyed;

    private:
        const utf8* _pName;
    };

    inline constexpr ProfileKey ProfileKey::kGameFrame{ "GT.Frame" };
    inline constexpr ProfileKey ProfileKey::kRenderFrame{ "RT.Frame" };
    inline constexpr ProfileKey ProfileKey::kGPUFrame{ "GPU.Frame" };
    inline constexpr ProfileKey ProfileKey::kDrawIndirectCalls{ "RT.Draw.indirectCalls" };
    inline constexpr ProfileKey ProfileKey::kDrawGPUBatchCount{ "RT.Draw.gpuBatchCount" };
    inline constexpr ProfileKey ProfileKey::kGraphTransitions{ "RT.Graph.transitions" };
    inline constexpr ProfileKey ProfileKey::kCanvasQuads{ "UI.CanvasQuads" };
    inline constexpr ProfileKey ProfileKey::kTextureStreamingTextures{ "RT.TextureStreaming.textures" };
    inline constexpr ProfileKey ProfileKey::kTextureStreamingBelowWanted{ "RT.TextureStreaming.belowWanted" };
    inline constexpr ProfileKey ProfileKey::kTextureStreamingMissingMips{ "RT.TextureStreaming.missingMips" };
    inline constexpr ProfileKey ProfileKey::kTextureStreamingResidentBytes{ "RT.TextureStreaming.residentBytes" };
    inline constexpr ProfileKey ProfileKey::kTextureStreamingPoolBytes{ "RT.TextureStreaming.poolBytes" };
    inline constexpr ProfileKey ProfileKey::kTextureStreamingBytesInFlight{ "RT.TextureStreaming.bytesInFlight" };
    inline constexpr ProfileKey ProfileKey::kTextureUploadWaiting{ "RT.TextureUpload.waiting" };
    inline constexpr ProfileKey ProfileKey::kObjectsSpawned{ "Scene.ObjectsSpawned" };
    inline constexpr ProfileKey ProfileKey::kObjectsDestroyed{ "Scene.ObjectsDestroyed" };

    /** @brief 텍스처 스트리밍 카운터(`RT.TextureStreaming.*` · `RT.TextureUpload.waiting`)의 마지막 프레임 값입니다. HUD `streaming` 과 렌더 디버거 창이 읽고, 쓰는 쪽은 `TextureCache.cpp` 다. */
    struct SW_API TextureStreamingCounters
    {
        uint64 _textureCount{ 0 };     ///< 스트리밍하는 텍스처
        uint64 _belowWantedCount{ 0 }; ///< 원하는 밉보다 거친 밉만 올라온 텍스처
        uint64 _missingMipCount{ 0 };  ///< 그 밉 차의 합
        uint64 _uploadsWaiting{ 0 };   ///< 프레임 상한에 밀린 업로드
        uint64 _residentBytes{ 0 };
        uint64 _poolBytes{ 0 };
        uint64 _bytesInFlight{ 0 };

        /** @brief @p profiler 의 지난 프레임 값을 모읍니다. */
        [[nodiscard]] static TextureStreamingCounters read( FrameProfilerSubsystem& profiler );
    };
} // namespace sw
