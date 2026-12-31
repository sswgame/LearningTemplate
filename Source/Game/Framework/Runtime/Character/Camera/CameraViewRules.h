/**
 * @file CameraViewRules.h
 * @brief 곳 · 캐릭터 · 좌석이 카메라 프리셋을 가리키고 고를 수 있는 시점을 제한하는 칸(`CameraViewRules`)과, 겹친 규칙을 하나로 접는 계산(`CameraViewSelection`)입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct CameraPresetDef;

    /**
     * @brief 시점 규칙 하나입니다. 둘 다 비면 규칙이 없습니다.
     * @details 프리셋만 적으면 그 시점으로 고정이고, 목록을 적으면 플레이어가 그 안에서 고른다(프리셋은 고른 것이 목록에 없을 때의 시작 시점).
     *          시네머신 트리거 볼륨 · 언리얼 폰마다의 카메라 모드(Lyra `DefaultCameraMode`)가 가상 카메라를 가리키는 자리다.
     */
    REFLECT()
    struct SW_GAME_API CameraViewRules
    {
        REFLECT_BODY();

        PROPERTY( DisplayName = "Preset", Tooltip = "Camera preset shown while this applies; alone it fixes the view, with Allowed Presets it is the view to start in" )
        CatalogKey<CameraPresetDef> _preset{};
        PROPERTY( DisplayName = "Allowed Presets", Tooltip = "Camera presets the player may switch between while this applies; empty adds no limit" )
        vector<CatalogKey<CameraPresetDef>> _listAllowed{};

        bool empty() const { return _preset.empty() && _listAllowed.empty(); }
        bool operator==( const CameraViewRules& other ) const { return _preset == other._preset && _listAllowed == other._listAllowed; }
    };

    /**
     * @class CameraViewSelection
     * @brief 지금 걸린 시점 규칙들을 바깥에서 안쪽 순으로 접어(경기 → 캐릭터 → 곳 · 좌석), 보일 프리셋과 고를 수 있는 프리셋을 정합니다.
     * @details 바깥 제한이 늘 이긴다. 경기가 1인칭만 허용하면 3인칭을 가리키는 탈것에 타도 1인칭이다. 안쪽 규칙은 바깥이 허용한 것 가운데서만 좁힌다.
     */
    class SW_GAME_API CameraViewSelection
    {
    public:
        void clear();
        /**
         * @brief 안쪽 규칙 하나를 더합니다.
         * @details 목록이 있으면 바깥 목록과 겹치는 것만 남긴다. 겹치는 것이 없으면 그 규칙은 버린다(고를 시점이 없는 화면을 만들지 않는다).
         *          목록 없이 프리셋만 있으면 바깥 목록에 든 것일 때만 고정한다.
         */
        void apply( const CatalogKey<CameraPresetDef>& preset, const vector<CatalogKey<CameraPresetDef>>& listAllowed );
        void apply( const CameraViewRules& rules ) { apply( rules._preset, rules._listAllowed ); }

        /** @brief 한 프리셋으로 고정돼 플레이어가 고를 것이 없으면 true 입니다. */
        bool isFixed() const { return _bFixed; }
        /** @brief 고정이거나 고를 수 있는 목록이 있으면 true 입니다. */
        bool isRestricted() const { return _bFixed || _listAllowed.empty() == false; }
        /** @brief 플레이어가 @p id 를 볼 수 있는지입니다. */
        bool isAllowed( const hashed_string& id ) const;
        /**
         * @brief 보일 프리셋입니다. 제한이 없으면 @p selected 그대로입니다.
         * @param restrictedChoice 제한이 걸린 동안 플레이어가 고른 프리셋입니다. 허용된 것이면 먼저다. 그다음은 평소에 고른 @p selected, 규칙이 가리킨 프리셋, 목록의 첫 프리셋이다.
         */
        [[nodiscard]] hashed_string choose( const hashed_string& selected, const hashed_string& restrictedChoice ) const;

    private:
        vector<CatalogKey<CameraPresetDef>> _listAllowed{}; ///< 고를 수 있는 프리셋(가장 바깥 규칙이 적은 순서). 비면 제한 없음
        CatalogKey<CameraPresetDef>         _preset{};      ///< 마지막으로 걸린 규칙이 가리킨 프리셋
        bool                                _bFixed{ false };
    };
} // namespace sw
