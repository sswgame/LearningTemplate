/**
 * @file ContentRulesComponent.h
 * @brief 씬(게임 · 미니게임)의 콘텐츠 규칙 선언과 고른 값을 듭니다. 값은 세계의 것이라 세이브에 실리고 서버에서 클라이언트로 복제됩니다.
 * @details 마인크래프트 게임 규칙 자리다 — 사람마다의 화면 · 소리 · 조작 설정은 `UserSettingsSubsystem` 이 따로 든다. 바꾸는 쪽은 권한이 있는 월드(혼자 · 서버)뿐이다.
 *          연령 등급은 선언의 제한으로 걸린다: 고른 값은 그대로 두고 읽는 값만 누른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRuleDef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ContentRuleCatalog;
    class GameObjectManager;

    /**
     * @class ContentRulesComponent
     * @brief 규칙 선언 · 지역 등급 표 · 고른 값입니다. 다른 컴포넌트는 `readRule` 로 적용 값을 읽습니다.
     */
    REFLECT( Category = "Framework", DisplayName = "Content Rules", Tooltip = "Content rules of this world and their age limits" )
    class SW_GAME_API ContentRulesComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ContentRulesComponent );

        static constexpr bool  kStateBytesRoot = true;
        static constexpr int32 kNotDeclared    = -1; ///< 감시 값 — 선언하지 않은 id

        explicit ContentRulesComponent( GameObject& owner );
        ~ContentRulesComponent() override;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        SW_DECLARE_STATE_IO_IN_PLACE();

        /** @brief 씬에서 규칙 @p id 를 선언한 컴포넌트의 적용 값입니다. 선언한 게임이 없으면 비어 있고, 읽는 쪽은 자기 설정을 그대로 씁니다. */
        static optional<int32> readRule( const GameObjectManager* pManager, const hashed_string& id );
        /** @brief 규칙 @p id 가 켜져 있는지입니다. 값 0(끔)만 false 이고, 선언하지 않은 게임은 켠 것입니다. */
        static bool isRuleOn( const GameObjectManager* pManager, const hashed_string& id );
        /** @brief 혈흔(`content.blood`)을 그려도 되는지입니다. 피 데칼 · 몸의 피 칠 · 절단면의 피가 읽습니다. */
        static bool isBloodShown( const GameObjectManager* pManager );
        /** @brief 마이크(`content.microphone`)를 써도 되는 연령인지입니다. 녹음이라 선언하지 않은 게임은 안 됩니다. 플레이어 동의(`MicrophoneDevice::hasConsent`)는 따로 봅니다. */
        static bool isMicrophoneAllowed( const GameObjectManager* pManager );
        /** @brief 규칙 `difficulty` 의 값으로 @p listScale 에서 고른 배율입니다(범위 밖 값은 끝 항목). 선언이 없거나 표가 비면 1 입니다. */
        static float32 computeDifficultyScale( const GameObjectManager* pManager, const vector<float32>& listScale );

        /** @brief 선언한 규칙입니다. `_catalog` 를 지정하면 그 카탈로그의 것입니다. */
        const vector<ContentRuleDef>& getRules() const;
        /** @brief 방 설정 초안입니다. 이 세계의 규칙이 아니라 로비에 보낼 값이라 `readRule` · 플래그 반영에서 빠지고 클라이언트도 바꿉니다. */
        bool isRoomDraft() const { return _bRoomDraft == SW_TRUE; }
        /** @brief 고른 값을 모두 선언 기본값으로 되돌립니다. 권한 있는 월드만 바꿉니다. */
        void                  resetRules();
        const ContentRuleDef* findRule( const hashed_string& id ) const;
        /** @brief 고른 값(없으면 선언 기본값)입니다. 나이 제한 전입니다. */
        int32 getChosenValue( const ContentRuleDef& rule ) const;
        /** @brief 나이 제한을 건 적용 값입니다. */
        int32 getEffectiveValue( const ContentRuleDef& rule ) const { return rule.limitValue( getChosenValue( rule ), getAllowedAge() ); }

        /** @brief 값을 정합니다. 모르는 id · 범위 밖 · 권한 없는 월드(클라이언트)면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Rules", Exec ) bool setRule( const hashed_string& id, int32 value );
        /** @brief 다음 값으로 넘깁니다(끝이면 처음). 화면의 줄 누름입니다. */
        [[nodiscard]] FUNCTION( Category = "Rules", Exec ) bool cycleRule( const hashed_string& id );
        /** @brief 확인한 나이와 보호자 잠금 상한을 정합니다. 없으면 `ContentRegionRating::kUnknownAge`(-1)입니다. 권한 있는 월드만 바꿉니다. */
        [[nodiscard]] FUNCTION( Category = "Rules", Exec ) bool setAgeLimits( int32 playerAge, int32 lockAge );

        FUNCTION( Watch = "ContentRules.Value", Tooltip = "Effective value of rule key on the target (-1 when not declared)" )
        int32 readValue( const hashed_string& id ) const;
        FUNCTION( Watch = "ContentRules.AllowedAge", Tooltip = "Age the content is limited to on the target" )
        int32 getAllowedAge() const { return ContentRegionRating::computeAllowedAge( _listRating, _region, _playerAge, _lockAge ); }

        /** @brief 이 월드가 규칙을 바꿀 수 있는가(서버 · 단독 실행)입니다. 온라인 클라이언트는 복제받은 값을 읽기만 합니다. */
        bool hasWorldAuthority() const;

    private:
        FUNCTION( DevOnly )
        void mirrorFlags();

    private:
        PROPERTY( Category = "Rules", DisplayName = "Rules" )
        vector<ContentRuleDef> _listRule{};
        PROPERTY( Category = "Rules", DisplayName = "Rule Catalog", Tooltip = "Shared rule declarations; used instead of the inline rules" )
        AssetRef<ContentRuleCatalog> _catalog;
        PROPERTY( Category = "Rules", DisplayName = "Room Draft", Tooltip = "Holds the room settings of a lobby instead of this world's rules" )
        uint8 _bRoomDraft : 1;
        PROPERTY( Category = "Rating", DisplayName = "Region Ratings" )
        vector<ContentRegionRating> _listRating{};
        PROPERTY( Category = "Rating", DisplayName = "Region", Tooltip = "Region of this build, matched against the ratings" )
        hashed_string _region{};
        PROPERTY( RuntimeState, Replicated, MaxCount = 4096 )
        string _overrides{}; ///< 고른 값 "id=value;" 목록 — 선언이 바뀌어도 남은 id 는 살고 사라진 id 는 읽히지 않는다
        PROPERTY( RuntimeState, Replicated )
        int32 _playerAge{ ContentRegionRating::kUnknownAge };
        PROPERTY( RuntimeState, Replicated )
        int32                              _lockAge{ ContentRegionRating::kUnknownAge };
        SharedAssetRef<ContentRuleCatalog> _pCatalog; ///< `_catalog` 를 `onBeginPlay` 에서 받는다
    };
} // namespace sw
