/**
 * @file HandCraftFragment.h
 * @brief 손으로 하는 제작(연금 · 단조 · 숫돌질)입니다. 작업대 · 도구 아이템의 조각이 손놀림의 순서와 간격을 적고, `HandCraft` 가 누른 차례와 때를 판정합니다.
 * @details 버튼 하나로 끝나는 제작(`Crafter::craft`)과 달리 결과 품질이 손놀림에 달렸습니다(킹덤 컴의 손 연금 · 단조 · 숫돌). 결과를 내는 조합법 · 수리량도 조각의 데이터입니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 손 제작의 결과 품질입니다. */
    ENUM()
    enum class HandCraftQuality : uint8
    {
        Failed = 0, ///< 틀린 손놀림이 허용보다 많다
        Good,       ///< 차례는 맞았고 때가 조금 어긋났다
        Perfect,    ///< 모두 맞고 모두 딱 맞는 때였다
    };

    /**
     * @brief `<HandCraft actions="Grind,Boil" times="1,2" perfectWindow="0.1" goodWindow="0.6" goodRecipe="brew"/>` 조각입니다.
     * @details `times` 는 앞 손놀림(첫 것은 시작)부터의 간격(초)이고 `actions` 와 길이가 같아야 합니다.
     */
    REFLECT()
    struct SW_GAME_API HandCraftFragment
    {
        REFLECT_BODY();

        static constexpr const utf8* kFragmentName = "HandCraft";

        PROPERTY( Name = "actions", Required )
        vector<hashed_string> _listAction{};
        PROPERTY( Name = "times", Min = 0, Required )
        vector<float32> _listTime{};
        PROPERTY( Min = 0.0, Units = s )
        Duration _perfectWindow{ Duration::fromMilliseconds( 100 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _goodWindow{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Min = 0 )
        int32 _allowedFailures{ 0 }; ///< 이만큼까지 어긋나도 `Good` 이다
        PROPERTY( Name = "goodRecipe" )
        hashed_string _goodRecipeID{}; ///< `Good` 에 만드는 조합법(`RecipeCatalog`)
        PROPERTY( Name = "perfectRecipe" )
        hashed_string _perfectRecipeID{};
        PROPERTY( Min = 0.0 )
        float32 _goodRestore{ 0.0f }; ///< `Good` 에 채우는 무기 내구도(숫돌)
        PROPERTY( Min = 0.0 )
        float32 _perfectRestore{ 0.0f };

        const hashed_string& findRecipe( HandCraftQuality quality ) const;
        float32              getRestore( HandCraftQuality quality ) const;

    private:
        /** @brief 품질 하나의 결과 칸(조합법 · 채우는 내구도)을 가리키는 줄입니다(표는 .cpp 의 `findQualityResult`). 품질을 더하면 그 표의 한 줄을 더한다. */
        struct QualityResult;
        /** @brief @p quality 의 줄입니다. 결과가 없는 품질(`Failed`)은 nullptr 입니다. */
        static const QualityResult* findQualityResult( HandCraftQuality quality );
    };

    /** @brief 진행 중인 손 제작 하나입니다. 조각은 부르는 쪽이 도구 id 로 다시 찾아 넘깁니다(상태에는 정의 포인터를 두지 않는다). */
    REFLECT()
    class SW_GAME_API HandCraft
    {
    public:
        REFLECT_BODY();

        /** @brief @p toolID 작업대에서 시작합니다. 조각의 손놀림이 비었거나 간격 수와 다르면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool start( const hashed_string& toolID, const HandCraftFragment& definition );
        void               update( GameSeconds frameTime );
        /** @brief 손놀림 하나입니다. 마지막 것이면 품질을 돌려주고 제작을 끝냅니다. 제작 중이 아니면 비어 있습니다. */
        optional<HandCraftQuality> act( const HandCraftFragment& definition, const hashed_string& action );

        bool                 isActive() const { return _toolID.empty() == false; }
        const hashed_string& getToolID() const { return _toolID; }
        int32                getStep() const { return _step; }

    private:
        PROPERTY( RuntimeState )
        hashed_string _toolID{};
        PROPERTY( RuntimeState, Min = 0 )
        float32 _sinceAction{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _step{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _failureCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _perfectCount{ 0 };
    };
} // namespace sw
