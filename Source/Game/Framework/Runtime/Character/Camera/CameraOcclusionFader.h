/**
 * @file CameraOcclusionFader.h
 * @brief 카메라 가림(`<Occlusion>`)의 페이드 상태입니다. 가린 물체마다 불투명도를 1 과 프리셋 `opacity` 사이에서 시간으로 옮깁니다.
 * @details 씬을 모르는 순수 상태라 GPU 없이 테스트한다. 디렉터 컴포넌트가 프레임마다 가린 물체 id 를 넣고, 나온 값을 메시에 준다(`MeshComponent::setCameraFadeOnObject`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Renderer/Interface/InstanceCameraFade.h"

namespace sw
{
    struct CameraOcclusionDef;

    /**
     * @class CameraOcclusionFader
     * @brief 가린 물체 목록을 받아 들어갈 때 흐리고 나올 때 되돌립니다. 둘 다 `fade` 동안 곧게 간다(Cinemachine Deoccluder 의 Damping 자리).
     * @details 다 돌아온(불투명도 1) 물체는 한 걸음 더 남겼다가 뺀다 — 부르는 쪽이 마지막 값 1 을 메시에 쓸 기회를 받는다.
     *          목록은 쥐고 다시 쓰므로 가린 물체 수가 늘 때만 할당한다.
     */
    class SW_GAME_API CameraOcclusionFader
    {
    public:
        /** @brief 페이드 중인 물체 하나입니다. */
        struct Occluder
        {
            uint64  _objectID{ 0 };
            float32 _opacity{ 1.0f }; ///< 지금 불투명도(1 이면 처리 없음)
            uint8   _bHit{ 0 };       ///< 이번 걸음의 질의에 닿았다(가렸다)
        };

        /** @brief @p listHitObjectID(이번 프레임 가린 오브젝트 id)으로 @p deltaTime 초를 나아갑니다. 프리셋 방식이 None 이면 모두 되돌아간다. */
        void step( const CameraOcclusionDef& def, const vector<uint64>& listHitObjectID, float32 deltaTime );
        /** @brief 지금 페이드 중인 물체들입니다. 이번 걸음에 1 로 돌아온 것도 들어 있다. */
        const vector<Occluder>& getOccluders() const { return _listOccluder; }
        /** @brief 물체 @p objectID 의 페이드 항목입니다. 목록에 없으면 nullptr 입니다. */
        const Occluder* findOccluder( uint64 objectID ) const;
        /** @brief 물체 @p objectID 의 지금 불투명도입니다. 목록에 없으면 1 입니다. */
        float32 findOpacity( uint64 objectID ) const;
        /** @brief 지금 값을 메시에 줄 꼴입니다. 다 돌아온 물체는 방식 None 이다. */
        InstanceCameraFade makeFade( const Occluder& occluder ) const;
        /** @brief 지금 페이드의 방식입니다(마지막으로 None 이 아니었던 프리셋의 것). */
        CameraOcclusionMode getMode() const { return _mode; }
        /** @brief 물체 집합(들어오거나 빠진 물체)이 바뀔 때마다 오르는 번호입니다. 부르는 쪽은 이 번호가 바뀔 때만 계층을 다시 모은다. */
        uint32 getSetVersion() const { return _setVersion; }
        void   clear()
        {
            _listOccluder.clear();
            ++_setVersion;
        }

    private:
        vector<Occluder>    _listOccluder;
        CameraOcclusionMode _mode{ CameraOcclusionMode::None }; ///< 마지막 걸음의 방식(프리셋이 바뀌어 None 이 되어도 나오는 페이드는 그 방식으로 그린다)
        uint32              _setVersion{ 0 };
    };
} // namespace sw
