/**
 * @file AbilityCueItemDef.h
 * @brief 게임플레이 큐(`<AbilityCue>`)가 내는 연출 항목(`<Item type=…/>`) 하나의 정의와 종류 등록 표, 재생 중인 항목의 인터페이스입니다.
 * @details 큐 하나는 항목 목록이다(언리얼 `GameplayCueNotify_Burst` · `_Looping` 의 Burst Effects 목록 자리). 항목마다 언제 · 어디에 · 얼마나(머리 칸, `AbilityCueItemParams`)와 무엇을(종류, `IAbilityCueItem`)을 갖는다.
 *          종류를 더할 때 고치는 곳은 등록 줄 하나이고(`AbilityCueItemEntry`), 머리 칸을 더할 때는 `AbilityCueItemParams` 의 한 줄이다.
 *          전용 서버도 같은 카탈로그 파일을 읽어 검사하므로 종류 표는 Runtime 에 있다. 재생은 클라이언트 창구(`AbilityCueSink`)만 부른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/XML/NamedText.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class ValidationContext;
    struct AbilityCueDef;
    struct SurfaceSample;

    /**
     * @brief 큐 항목(`<Item type=…/>`)의 머리 칸입니다. 종류와 상관없이 모든 항목이 갖는다. 나머지 속성은 종류가 제 인자 구조체로 읽는다(`_listArgument`).
     * @details 거르기(조건 · 확률 · 품질 · 표면)는 지연이 끝나 항목이 실제로 나가는 때 한 번 본다. 지연 · 수명은 게임 시간이다.
     */
    REFLECT()
    struct SW_GAME_API AbilityCueItemParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _type{}; ///< 등록된 종류 이름(`AbilityCueItemEntry`)
        PROPERTY( Min = 0, Units = s )
        Duration _delay{}; ///< 큐가 시작한 뒤 나가기까지의 시간
        PROPERTY( Min = 0, Units = s )
        optional<Duration> _lifetime{}; ///< 나간 뒤 멈추기까지의 시간. 비면 스스로 끝나거나 쥔 것(이펙트 · 구간 알림)이 풀릴 때 멈춘다
        PROPERTY( Name = "stopTag" )
        TagID _stopTag{}; ///< 대상이 이 태그를 받으면 멈춘다(다른 동작이 끈다). 이 태그가 이미 있으면 내지 않는다
        PROPERTY( Units = m )
        float3 _offset{}; ///< 자리에 더할 오프셋. 소켓을 적으면 소켓 공간, 아니면 월드 축이다
        PROPERTY()
        hashed_string _socket{}; ///< 대상의 소켓 이름. 비면 큐의 자리
        PROPERTY()
        bool _bAttach{ false }; ///< 대상(소켓이 있으면 소켓)을 따라 움직인다. 대상이 사라지면 함께 멈춘다
        PROPERTY()
        bool _bOnRemoved{ false }; ///< 켜면 이펙트가 풀릴 때만 낸다. 끄면 걸림 · 실행 때만 낸다
        PROPERTY()
        string _when{}; ///< 낼 조건식. 대상의 태그와 월드 플래그를 읽는다. 비면 늘 낸다
        PROPERTY( Min = 0, Max = 1 )
        float32 _chance{ 1.0f };
        PROPERTY( Name = "surface" )
        vector<hashed_string> _listSurface{}; ///< 자리 아래의 표면 종류가 이 가운데 있을 때만 낸다. 비면 가리지 않는다
        PROPERTY( Min = 0, Units = m )
        float32 _surfaceReach{ 2.0f }; ///< 자리에서 표면을 찾아 내려가는 거리
        PROPERTY( Name = "quality" )
        vector<hashed_string> _listQuality{}; ///< 지금 품질 등급이 이 가운데 있을 때만 낸다. 비면 가리지 않는다
        PROPERTY()
        ExtraAttributeList<NamedText> _listArgument{}; ///< 종류가 읽을 나머지 속성
    };

    /** @brief 항목 하나가 나갈 자리입니다. */
    struct AbilityCuePlacement
    {
        float4x4 _world{};            ///< 소켓이 없으면 옮김만 든다
        bool     _bOriented{ false }; ///< 소켓의 회전 · 크기까지 따른다. 끄면 위치만 옮겨 프리팹에 적은 회전 · 크기를 지킨다
    };

    /** @brief 항목 하나를 내는 데 필요한 것입니다(`IAbilityCueItem::play`). */
    struct AbilityCuePlayContext
    {
        GameObjectManager&   _manager;
        AbilityCuePlacement  _placement{};
        const SurfaceSample* _pSurface{ nullptr }; ///< 자리 아래의 표면. 거르기나 종류(`needsSurface`)가 찾았을 때만 있다
        uint32               _playID{ 0 };         ///< 이 재생의 번호(씬에서 겹치지 않는다, 0 이 아니다)
        bool                 _bHeld{ false };      ///< 끝까지 쥐고 있어야 하는 재생이다(붙음 · 수명 · 풀리는 이펙트). 끄면 던지고 잊어도 된다
        bool                 _bAttached{ false };
    };

    /** @brief 재생 중인 항목 하나입니다. 큐 재생기(`AbilityCueSink.cpp`)가 쥐고 게임 스레드에서만 부른다. */
    class IAbilityCuePlayback
    {
    public:
        virtual ~IAbilityCuePlayback() = default;

        /** @brief 시간을 흘립니다. 아직 나는 중이면 true, 스스로 끝났으면 false 입니다. */
        [[nodiscard]] virtual bool update( GameObjectManager& manager, GameSeconds deltaTime ) = 0;
        /** @brief 붙은 항목의 자리를 옮깁니다. 자리가 없는 연출은 아무것도 하지 않는다. */
        virtual void move( GameObjectManager& /*manager*/, const AbilityCuePlacement& /*placement*/ ) {}
        /** @brief 멈추고 정리합니다. 스스로 끝난 재생에도 불리고, 여러 번 불려도 된다. */
        virtual void stop( GameObjectManager& manager ) = 0;
        /** @brief 두면 스스로 끝나는 재생입니다. false 인 재생은 수명도 풀릴 이펙트도 없으면 영원히 남으므로 재생기가 거절한다. */
        [[nodiscard]] virtual bool endsByItself() const = 0;
    };

    /** @brief 항목이 무엇을 내는지입니다. 종류마다 하나씩 구현하고 카탈로그가 공유한다(상태 없음). */
    class IAbilityCueItem
    {
    public:
        virtual ~IAbilityCueItem() = default;

        /** @brief 항목을 냅니다. 쥐고 있을 것이 없으면(원샷이거나 내지 못함) nullptr 입니다. */
        [[nodiscard]] virtual unique_ptr<IAbilityCuePlayback> play( const AbilityCuePlayContext& context ) const = 0;
        /** @brief 이 항목이 읽는 에셋 경로를 더합니다(미리 읽기). */
        virtual void collectAssetPaths( vector<string>& /*inoutListPath*/ ) const {}
        /** @brief 표면 위에 놓는 연출입니다. 자리 아래에 표면이 없으면 내지 않는다. */
        [[nodiscard]] virtual bool needsSurface() const { return false; }
        /** @brief 다른 큐를 부르는 항목이면 그 큐의 태그입니다. 아니면 무효 태그입니다. */
        [[nodiscard]] virtual TagID getLinkedCueTag() const { return TagID{}; }
    };

    /** @brief 큐 항목 하나의 정의입니다(`AbilityCueDef::_listItem`). */
    struct SW_GAME_API AbilityCueItemDef
    {
        AbilityCueItemParams              _head{}; ///< 머리 칸(인자 글 `_listArgument` 은 읽고 비운다)
        ConditionExpr                     _condition{};
        shared_ptr<const IAbilityCueItem> _pContent{};   ///< 무엇을 내는지(늘 있다)
        shared_ptr<const AbilityCueDef>   _pLinkedCue{}; ///< 다른 큐 항목이 가리키는 정의. 카탈로그가 다 읽은 뒤 잇는다

        /** @brief 읽은 칸 @p params 로 정의를 만듭니다. 종류 · 인자 · 조건식이 틀리면 @p context 에 오류를 남기고 nullptr 입니다. */
        [[nodiscard]] static shared_ptr<const AbilityCueItemDef> create( const AbilityCueItemParams& params, ValidationContext& context );
        /** @brief 코드가 정한 프리팹 스폰 항목입니다. */
        [[nodiscard]] static shared_ptr<const AbilityCueItemDef> makePrefab( const hashed_string& prefabPath );
        /** @brief 코드가 정한 카메라 흔들림 항목입니다. @p radius 가 0 이면 거리와 상관없다. */
        [[nodiscard]] static shared_ptr<const AbilityCueItemDef> makeCameraShake( float32 amplitude, Duration duration, float32 radius );
    };

    /** @brief 항목의 나머지 속성 @p listArgument 로 내용을 만드는 함수입니다. 틀리면 @p context 에 오류를 남기고 nullptr 입니다. */
    using AbilityCueItemFactoryFunction = shared_ptr<const IAbilityCueItem> ( * )( const vector<NamedText>& listArgument, ValidationContext& context );

    /**
     * @struct AbilityCueItemEntry
     * @brief 큐 항목 종류 하나의 등록 줄입니다. 종류를 더할 때 고치는 곳은 그 줄 하나다(게임 · 키트도 같다). 기본 종류는 `AbilityCueItemDef.cpp` 에 있다.
     */
    struct AbilityCueItemEntry
    {
        /** @brief 항목 종류의 정적 등록자입니다. */
        using AutoRegister = NamedEntryAutoRegister<AbilityCueItemEntry>;

        static constexpr const utf8* kEntryType     = "Ability cue item type";
        static constexpr const utf8* kLinkedCueName = "Cue"; ///< 다른 큐를 부르는 종류. 편집기가 이 항목의 `tag` 를 큐 참조로 보인다

        string_view                   _name{};
        AbilityCueItemFactoryFunction _pCreate{ nullptr };

        string_view getEntryName() const { return _name; }
        bool        isEntryValid() const { return _pCreate != nullptr; }
        /** @brief 등록 목록입니다. 이름은 대소문자를 보지 않고, 순서는 이름순이다. */
        SW_GAME_API static LockedRegistrationList<const AbilityCueItemEntry>& getEntries();
    };

    /** @brief 이름 → 큐 항목 종류 표입니다. 카탈로그를 읽는 작업자의 찾기와 모듈 로더의 등록이 겹치므로 목록이 잠금을 든다. */
    using AbilityCueItemRegistry = NamedEntryRegistry<AbilityCueItemEntry>;
} // namespace sw
