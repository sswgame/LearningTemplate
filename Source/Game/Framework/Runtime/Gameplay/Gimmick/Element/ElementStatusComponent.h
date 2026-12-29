/**
 * @file ElementStatusComponent.h
 * @brief 오브젝트 하나의 원소 상태(횃불 퍼즐 · 타는 상자)입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/DeferredStateRestore.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Element/ElementGrid.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Element/ElementRuleCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ElementStatusComponent
     * @brief 오브젝트 하나의 원소 상태입니다. 공용 원소 규칙 테이블을 따르는 1 × 1 격자이며 횃불, 타는 나무 상자, 얼음 덩어리에 씁니다. `applyStimulus( "Fire" )` 처럼 이름으로 자극을 가합니다.
     * @details 같은 오브젝트에 `GimmickTriggerComponent` 가 있으면 `_signalStatus` 상태가 있는 동안 신호를 1 로 둔다. 횃불 네 개를 Signal 트리거, And, 문 순서로
     *          연결하면 횃불 퍼즐이 된다. 스텝 간격은 테이블의 스텝 시간이며 결정적이다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Element Status", Tooltip = "One object's element state (torch, burning crate) from the shared element rule table" )
    class SW_GAME_API ElementStatusComponent : public Component
    {
    public:
        REFLECT_BODY();

        /** @brief 원소 격자를 코덱 상태 바이트로만 싣습니다(`io.reflected`, 격자는 제 값 코덱 `ElementGrid::serializeState`). */
        static constexpr bool kStateBytesRoot = true;

        explicit ElementStatusComponent( GameObject& owner );
        ~ElementStatusComponent() override = default;

        void onPostLoad() override;
        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 자극을 이름으로 가합니다(Fire, Water, Ice, Electric). 바뀌었으면 true 입니다. 알 수 없는 이름이거나 테이블이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Element", DevCommand )
        bool applyStimulus( const hashed_string& stimulus );
        /** @brief 상태가 있으면 true 입니다(Burning, Charged). */
        FUNCTION( Watch = "Element.HasStatus", Tooltip = "1 while the element status named key (Burning, Charged) is on the target" )
        bool hasStatus( const hashed_string& status ) const;
        /** @brief 재질 이름을 바꿉니다. 상태는 지웁니다. */
        void setMaterial( const hashed_string& material );
        /** @brief 원소 규칙 테이블 경로를 바꾸고 다시 만듭니다. 비우면 테이블이 없어 자극이 듣지 않는다(오류로 알린다). */
        void setTablePath( string_view path );

        /** @brief 원소 상태(재질 · 걸린 상태와 남은 값 · 스텝 시각)입니다. 테이블을 읽은 뒤(`onBeginPlay`)에 되돌린다. 읽기가 거절되면 읽기 전으로 되돌린다. */
        SW_DECLARE_STATE_IO_OR_REVERT();
        SW_DEFERRED_STATE_RESTORE( _restore );
        /** @brief 되돌린 상태로 트리거 신호를 다시 냅니다. */
        void onStateApplied( bool bRestored ) override;

    private:
        void rebuild();
        /** @brief 받아 둔 테이블로 1 × 1 격자를 새로 만듭니다. 테이블이 없으면 비어 있습니다. 상태를 읽을 때 쓴다. */
        [[nodiscard]] optional<ElementGrid> makeGrid() const;
        void                                publishSignal();

    private:
        PROPERTY( Category = "Element", DisplayName = "Rule Table", Tooltip = "Element rule table (required)" )
        AssetRef<ElementRuleCatalog> _tablePath;
        PROPERTY( Required, Category = "Element", DisplayName = "Material", Tooltip = "Material name in the table" )
        hashed_string _elementMaterial{};
        PROPERTY( Required, Category = "Element", DisplayName = "Signal Status", Tooltip = "Status that sets the gimmick trigger signal (Burning for torches)" )
        hashed_string _signalStatus{};
        PROPERTY( Category = "Element", DisplayName = "Start Status", Tooltip = "Stimulus applied at play start (Fire for a lit torch)" )
        hashed_string _startStimulus{};

        PROPERTY( CustomSave )
        optional<ElementGrid> _grid; ///< 테이블을 받은 뒤에만 있다(`rebuild`). 상태는 `serializeState` 가 `DeferredStateRestore::serializeSlot` 으로 싣는다
        PROPERTY( CustomSave )
        DeferredStateRestore                 _restore; ///< 테이블을 읽기 전에 받은 복원 바이트
        shared_ptr<const ElementRuleCatalog> _pTable;  ///< `_grid` 가 가리키는 공유 테이블(쥔 동안 산다)
        PROPERTY( NoSave )
        AssetReloadWatch<ElementRuleCatalog> _tableReload; ///< 테이블을 찾았을 때의 `SharedAssetCache<ElementRuleCatalog>::getReloadCount` 값. 달라지면 다시 만든다
    };
} // namespace sw
