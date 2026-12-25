/**
 * @file IWantedLevelSource.h
 * @brief 플레이어의 수배 단계를 가진 컴포넌트가 내보내는 리플렉션 인터페이스입니다. 조건 `wanted` 가 장르 키트를 모른 채 읽습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class IWantedLevelSource
     * @brief 지금 지역의 수배 단계를 내는 계약입니다(`PROPERTY( Interface = IWantedLevelSource )` 를 붙인 `WantedLevelPort`).
     */
    REFLECT( Interface, Category = "Law", DisplayName = "Wanted Level Source", Tooltip = "Contract of the component that knows the player's wanted level" )
    struct SW_GAME_API IWantedLevelSource
    {
        REFLECT_BODY();

        virtual ~IWantedLevelSource() = default;

        /** @brief 수배 단계입니다(0 은 수배 없음). 판이 열리지 않았으면 값이 없습니다. */
        [[nodiscard]] virtual optional<int32> findWantedLevel() const = 0;

        /** @brief 씬 @p pManager 의 수배 단계를 가진 것(씬에 하나)입니다. 없으면 nullptr 이고, 둘 이상이면 오류를 남기고 nullptr 입니다. */
        [[nodiscard]] static const IWantedLevelSource* findInScene( const GameObjectManager* pManager );
    };

    /** @brief 주인 @p TOwner 의 공개 `findWantedLevel` 로 계약을 넘기는 포트입니다. */
    template <typename TOwner>
    struct WantedLevelPort final : IWantedLevelSource
    {
        explicit WantedLevelPort( TOwner& owner ) noexcept
            : _owner{ owner }
        {
        }

        [[nodiscard]] optional<int32> findWantedLevel() const override { return _owner->findWantedLevel(); }

    private:
        InterfacePortOwner<TOwner> _owner;
    };
} // namespace sw
