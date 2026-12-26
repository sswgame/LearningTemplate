/**
 * @file ProfileKey.h
 * @brief 프로파일 구간 이름 상수입니다. 읽는 쪽(HUD · 에디터 창)이 프로파일러 서비스 헤더 없이 이름만 보게 따로 둔다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw
{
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
} // namespace sw
