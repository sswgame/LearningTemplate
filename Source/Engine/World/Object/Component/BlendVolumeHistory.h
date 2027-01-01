/**
 * @file BlendVolumeHistory.h
 * @brief 한 시점(카메라 · 리스너)이 값 묶음 볼륨마다 지금 섞고 있는 무게입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/World/Object/GameObject/ComponentHandle.h"

namespace sw
{
    class Duration;

    /**
     * @class BlendVolumeHistory
     * @brief 볼륨의 무게가 바뀔 때 블렌드 시간(`BlendVolumeComponent::_blendTime`)에 걸쳐 따라가게 합니다. 시점마다 하나를 들고 `BlendVolumeComponent::blendAt` 에 넘깁니다.
     * @details 언리얼 · 유니티 볼륨은 거리로만 섞어, 반경 0 인 방이나 순간이동 · 무게를 바꾸는 코드에서 한 프레임에 튄다. 그래서 무게에 시간을 하나 더 둔다(카메라 프리셋 블렌드와 같은 역할).
     *          기다릴 까닭이 없는 곳은 바로 목표로 간다: 처음 보는 볼륨(첫 프레임 · 막 올라온 셀과 레이어 · 능력 연출), 컷 뒤(`reset`), 시간이 흐르지 않은 프레임(정지 · 에디터 편집).
     */
    class SW_API BlendVolumeHistory
    {
    public:
        /** @brief 지금까지의 무게를 잊습니다. 다음 프레임은 모든 볼륨이 바로 목표 무게로 섞입니다(컷 · 씬 비움). */
        void reset();
        /**
         * @brief 프레임 하나를 엽니다. @p elapsedSeconds 는 세계 시계가 지금까지 흐른 시간입니다 — 차례를 건너뛴 시점(낮은 갱신 주기의 CCTV)도 흐른 만큼 따라간다.
         * @details shortcut: 한 시점을 같은 프레임에 두 번 열면(에디터의 카메라 미리보기) 둘째는 흐른 시간이 0 이라 바로 목표로 간다. 미리보기가 눈에 띄게 튀면 프레임 번호를 함께 받는다.
         */
        void beginFrame( float64 elapsedSeconds );
        /** @brief 볼륨 하나의 이번 프레임 무게입니다. @p target 쪽으로 무게 1 을 @p blendTime 에 가는 빠르기만큼 옮깁니다. 0 이면 바로 @p target 입니다. */
        float32 advance( ComponentHandle volume, float32 target, Duration blendTime );

    private:
        struct Entry
        {
            ComponentHandle _volume{};
            float32         _weight{ 0.0f };
        };

        vector<Entry> _listPrevious;          ///< 지난 프레임에 본 볼륨마다의 무게
        vector<Entry> _listCurrent;           ///< 이번 프레임에 본 볼륨마다의 무게
        float64       _elapsedSeconds{ 0.0 }; ///< 마지막 `beginFrame` 의 시각
        float32       _deltaSeconds{ 0.0f };  ///< 지난 `beginFrame` 뒤로 흐른 시간
    };
} // namespace sw
