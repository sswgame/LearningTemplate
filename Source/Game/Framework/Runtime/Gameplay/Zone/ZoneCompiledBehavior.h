/**
 * @file ZoneCompiledBehavior.h
 * @brief 읽을 때 처리기 표로 검사 · 해석한 지역 모듈(`ZoneCompiledBehavior`)과 프로필(`ZoneCompiledProfile`), 그 매개변수 · 위치 값 형식입니다. 처리기 계약은 `IZoneBehavior`.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"

#include "Game/Framework/Runtime/Gameplay/Zone/ZoneProfile.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class AbilityCatalog;
    class ActionValues;
    class GameObject;
    class GameObjectManager;
    class IZoneBehavior;
    enum class GameplayAuthority : uint8; // 판정 자리(`GameplayAuthority.h`) — 처리기가 고른다

    /** @brief 대상 하나의 위치 값입니다(처리기 · 식이 읽는다). 볼륨 모양으로 정규화돼 같은 프리셋이 어떤 모양에도 맞습니다. */
    struct ZoneSample
    {
        float3            _position{};              ///< 대상의 자리(발, 월드)
        float3            _center{};                ///< 당김 중심(월드) — 볼륨 중심 + 자리에서 준 오프셋
        float3            _flowDirection{};         ///< 대상 자리의 흐름 방향(단위, 월드). 흐름 점이 없으면 0
        float32           _zoneDepth01{ 0.0f };     ///< 가장자리 0 → 중심 1(볼륨 모양 기준). 표면은 1
        float32           _distanceToCenter{};      ///< 당김 중심까지의 수평 거리(m)
        float32           _immersion{ 0.0f };       ///< 유체에 잠긴 비율(0..1)
        float32           _timeInside{ 0.0f };      ///< 들어온 뒤 게임 초
        float32           _impactSpeed{ 0.0f };     ///< 부딪힌 상대 속도(m/s, 부딪힘 입력만)
        float32           _contactNormalUp{ 0.0f }; ///< 접촉 법선의 위쪽 성분(-1..1, 부딪힘 · 디딤 입력만)
        const GameObject* _pTarget{ nullptr };      ///< 값을 묻는 대상(`zoneAttribute(Target, <속성>)`)
    };

    /** @brief 식이 읽는 위치 값 칸입니다. */
    struct ZoneSampleContextKey
    {
        using Type                      = const ZoneSample;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "ZSMP" );
    };

    /** @brief 매개변수 값의 형식입니다. */
    ENUM()
    enum class ZoneParamType : uint8
    {
        Number = 0, ///< 수나 식 — 대상마다 평가한다
        Text,       ///< 이름(블랙보드 키 · 채널 · 영역) — 처리기가 그 이름 그대로 넘긴다
        Enum,       ///< 리플렉션 열거자 이름 — 읽을 때 한 번 값으로 바꾼다(철자 그대로)
        Vector,     ///< `x,y,z`
        Actions,    ///< 동작 목록(`;` 로 나눈 `GameActionCall` 글)
    };

    /** @brief 처리기가 선언하는 매개변수 하나입니다. 기본값이 nullptr 이면 필수입니다. 열거 칸은 `makeEnum` 으로 만든다. */
    struct ZoneParamInfo
    {
        const utf8*   _pName{ nullptr };
        ZoneParamType _type{ ZoneParamType::Number };
        const utf8*   _pDefault{ nullptr };
        const EnumInfo* ( *_pFindEnum )(){ nullptr }; ///< Enum — 그 열거형의 `EnumNameCache::findEnumInfo<E>`

        /** @brief 열거형 @p E 의 칸입니다. 기본값도 열거자라 철자가 코드와 어긋나지 않는다(언리얼 `UPROPERTY` 열거 칸 · Godot `PROPERTY_HINT_ENUM` 자리). */
        template <typename E>
        static ZoneParamInfo makeEnum( const utf8* pName, E defaultValue )
        {
            return ZoneParamInfo{ pName, ZoneParamType::Enum, EnumNameCache::getEnumName( defaultValue ), &EnumNameCache::findEnumInfo<E> };
        }
    };

    /** @brief 읽을 때 형식대로 해석한 매개변수 하나입니다. */
    struct ZoneCompiledParam
    {
        hashed_string          _name{};
        ZoneParamType          _type{ ZoneParamType::Number };
        ConditionExpr          _expr{};                  ///< Number
        string                 _text{};                  ///< Text(원문은 모든 형식이 든다 — 인스펙터 · 진단)
        hashed_string          _textName{};              ///< Text — 원문의 이름. 처리기가 사건마다 이름을 다시 찾지 않게 읽을 때 한 번 짓는다
        int64                  _enumValue{ 0 };          ///< Enum
        float3                 _vector{};                ///< Vector
        vector<GameActionCall> _listCall{};              ///< Actions
        const EnumInfo*        _pEnum{ nullptr };        ///< Enum — `getEnum<E>` 가 형식을 견준다
        float32                _missingValue{ 0.0f };    ///< Number — 식이 값을 내지 못할 때(대상에 없는 속성 · 0 나누기)의 값. 처리기 표의 기본값(칸을 적지 않은 것과 같다), 기본값이 없으면 0
        uint8                  _bExtraValue{ SW_FALSE }; ///< 처리기 표에 없는 수치 칸 — 동작이 이름으로 읽는 값(`ActionValues`)

        /** @brief 수치 칸의 식이 문맥(대상 속성 · 위치 값 · 태그 · 플래그)을 읽으면 true 입니다. 수만 든 식은 읽을 때 값이 정해진다. */
        bool usesContext() const;
    };

    /** @brief 경우 목록의 한 줄(조건 · 동작)입니다. */
    struct ZoneCompiledCase
    {
        hashed_string          _name{};
        ConditionExpr          _condition{};
        vector<GameActionCall> _listCall{};
    };

    /** @brief 읽을 때 검사 · 해석을 마친 모듈 하나입니다. 처리기는 이것만 읽습니다(글을 다시 해석하지 않는다). */
    class SW_GAME_API ZoneCompiledBehavior
    {
    public:
        hashed_string             _name{};
        hashed_string             _type{};
        const IZoneBehavior*      _pProcessor{ nullptr };
        ConditionExpr             _condition{};
        ZoneTargetRole            _target{ ZoneTargetRole::Occupant };
        vector<ZoneCompiledParam> _listParam{};
        vector<ZoneCompiledCase>  _listCase{};
        optional<uint32>          _nearbyRadiusParam{}; ///< 근처 대상(`ZoneTargetRole::Nearby`)의 반경 칸 `radius` 의 `_listParam` 번호. 컴파일이 한 번 찾는다(대상을 고를 때마다 이름으로 찾지 않는다)

        /** @brief 이름의 매개변수입니다(처리기 표에 있는 이름이면 늘 있다 — 기본값으로 채웠다). 사건마다 읽는 처리기는 이름 대신 표 번호(`getParam`)로 읽는다. */
        const ZoneCompiledParam* findParam( const hashed_string& name ) const;
        /**
         * @brief 처리기 표(`IZoneBehavior::collectParamInfo`)의 @p slot 번째 칸입니다. 컴파일이 표 순서대로 `_listParam` 앞자리에 채운다.
         * @details 사건(체류 · 진입)마다 이름을 해시해 훑지 않게 칸을 번호로 읽는다(언리얼이 `FName` 을 미리 풀어 두는 자리). 표 밖의 번호면 멈춘다.
         */
        const ZoneCompiledParam& getParam( uint32 slot ) const
        {
            SW_ASSERT( slot < _listParam.size() && _listParam[slot]._bExtraValue == SW_FALSE );
            return _listParam[slot];
        }
        /**
         * @brief 수치 칸 @p slot 을 @p context 로 평가합니다. 값이 없으면(NaN · 무한 — 대상에 없는 속성) 그 칸의 기본값입니다(`ZoneCompiledParam::_missingValue` — 칸을 적지 않은 것과 같다).
         * @details 0 이 늘 "영향 없음" 은 아니다 — 중력 배율 · 마찰은 1 이 영향 없음이라 0 으로 접으면 무중력 · 빙판이 된다.
         */
        float32 evaluateNumber( uint32 slot, const GameplayContext& context ) const { return evaluateNumber( getParam( slot ), context ); }
        /** @brief 찾아 둔 칸 @p param 을 평가합니다. 수치 칸이 아니면 0 이고, 나머지는 번호판과 같다. */
        static float32 evaluateNumber( const ZoneCompiledParam& param, const GameplayContext& context );
        /** @brief 글 칸 @p slot 입니다. */
        const string& getText( uint32 slot ) const { return getParam( slot )._text; }
        /** @brief 글 칸 @p slot 의 이름(블랙보드 키 · 채널 · 영역)입니다. */
        const hashed_string& getTextName( uint32 slot ) const { return getParam( slot )._textName; }
        /** @brief 열거 칸 @p slot(`ZoneParamInfo::makeEnum<E>`)입니다. 읽을 때 검사했으므로 늘 선언된 열거자다. 다른 열거형으로 읽으면 멈춘다. */
        template <typename E>
        E getEnum( uint32 slot ) const
        {
            const ZoneCompiledParam& param = getParam( slot );
            SW_ASSERT( param._type == ZoneParamType::Enum && param._pEnum == EnumNameCache::findEnumInfo<E>() );
            return static_cast<E>( param._enumValue );
        }
        /** @brief 벡터 칸 @p slot 입니다. */
        float3 getVector( uint32 slot ) const { return getParam( slot )._vector; }
        /** @brief 동작 칸 @p slot 입니다. */
        const vector<GameActionCall>& getActions( uint32 slot ) const { return getParam( slot )._listCall; }
        /** @brief 처리기 표 밖의 수치 칸(동작이 읽는 값)을 대상마다 평가해 @p outValues 에 넣습니다. */
        void evaluateActionParams( const GameplayContext& context, ActionValues& outValues ) const;
    };

    /**
     * @class ZoneCompiledProfile
     * @brief 합친 프로필(배치 덮어쓰기까지)을 처리기 표로 검사 · 해석한 한 벌입니다. 볼륨 · 표면 입력이 시작할 때 하나씩 만든다.
     */
    class SW_GAME_API ZoneCompiledProfile
    {
    public:
        /**
         * @brief @p profile 을 컴파일합니다. 모르는 종류 · 매개변수, 빠진 필수, 틀린 식 · 동작, 카탈로그에 없는 이펙트 · 스킬(@p pCatalog)은 오류를 남기고 false 입니다(빈 프로필로 남는다).
         * @param sourceName 오류에 적는 이름(프로필 경로 · 배치 오브젝트)입니다.
         */
        [[nodiscard]] bool compile( const ZoneProfile& profile, string_view sourceName, const AbilityCatalog* pCatalog );

        const vector<ZoneCompiledBehavior>& getModules() const { return _listModule; }
        bool                                isEmpty() const { return _listModule.empty(); }
        const string&                       getSourceName() const { return _sourceName; }

    private:
        vector<ZoneCompiledBehavior> _listModule;
        string                       _sourceName;
    };
} // namespace sw
