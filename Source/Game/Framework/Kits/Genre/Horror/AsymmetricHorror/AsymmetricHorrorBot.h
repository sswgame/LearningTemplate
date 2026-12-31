/**
 * @file AsymmetricHorrorBot.h
 * @brief 비대칭 공포의 봇입니다. 사람이 잡지 않은 생존자의 명령을 정하고(`decideSurvivor`), 살인마를 한 걸음 움직입니다(`stepKiller`).
 * @details 생존자 봇은 플레이어와 같은 명령(`AsymmetricHorrorCommand`)만 낸다. 살인마는 판의 자극(`AsymmetricHorrorMatch::collectKillerStimuli`)을 `AIPerception` 으로 감지해
 *          들기 → 갈고리 → 빈사 줍기 → 해치 닫기 → 추격 · 공격 → 사물함 뒤지기 → 발전기 순찰 · 걷어차기 · 판자 부수기 순으로 고른다. 난수를 쓰지 않아 같은 판이면 같은 판단이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Time/Duration.h"

#include "Game/Framework/Runtime/Character/AI/AIPerception.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AsymmetricHorrorMatch;

    /** @brief 무대 하나입니다. 생존자 · 발전기 · 탈출구는 하나 이상 있어야 하고, 나머지는 비어 있을 수 있습니다(`populate`). */
    REFLECT()
    struct SW_KIT_API AsymmetricHorrorMapLayout
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Start positions, one per survivor", Units = m, Meta = "Shape=Spots, ShapeOrigin=Scene" )
        vector<float3> _listSurvivorStart{};
        PROPERTY( Tooltip = "Generators in the order the killer patrols them", Units = m, Meta = "Shape=Spots, ShapeOrigin=Scene" )
        vector<float3> _listGenerator{};
        PROPERTY( Units = m, Meta = "Shape=Spots, ShapeOrigin=Scene" )
        vector<float3> _listHook{};
        PROPERTY( Units = m, Meta = "Shape=Spots, ShapeOrigin=Scene" )
        vector<float3> _listGate{};
        PROPERTY( Units = m, Meta = "Shape=Spots, ShapeOrigin=Scene" )
        vector<float3> _listPallet{};
        PROPERTY( Units = m, Meta = "Shape=Spots, ShapeOrigin=Scene" )
        vector<float3> _listWindow{};
        PROPERTY( Units = m, Meta = "Shape=Spots, ShapeOrigin=Scene" )
        vector<float3> _listLocker{};
        PROPERTY( Units = m, Meta = "Shape=Point, ShapeOrigin=Scene" )
        float3 _killerStart{};
        PROPERTY( Units = m, Meta = "Shape=Point, ShapeOrigin=Scene" )
        float3 _hatch{};
        PROPERTY( Tooltip = "Half size of the walkable area around the origin (X, Z)", Units = m, Meta = "Shape=Box, ShapeAxes=Ground, ShapeOrigin=Scene" )
        float2 _halfExtent{ 0.0f, 0.0f };

        /**
         * @brief 배치를 @p inoutMatch 에 세웁니다(`initialize` 뒤, `start` 전).
         * @return 생존자 · 발전기 · 탈출구가 없거나 무대 크기가 0 이하이거나 판이 받지 않으면 이유를 남기고 false 입니다.
         */
        [[nodiscard]] bool populate( AsymmetricHorrorMatch& inoutMatch ) const;
        /** @brief @p position 에서 @p direction 으로 갈 때 무대 밖으로 나가는 축을 뺀 방향입니다. */
        float3 limitMove( const float3& position, const float3& direction ) const;
    };

    /** @brief 생존자 하나가 한 걸음에 내는 명령입니다. 사람의 입력과 봇이 같은 모양을 쓴다. 디렉터의 상태 칸(받아 둔 입력) 원소로 실린다. */
    REFLECT()
    struct SW_KIT_API AsymmetricHorrorCommand
    {
        REFLECT_BODY();
        PROPERTY()
        float2 _move{ 0.0f, 0.0f };
        PROPERTY()
        uint8 _bUseTriggered : 1; ///< 이번에 눌렀다 — 곁의 일(스킬 체크 응답, 구출, 문, 치료, 수리, 판자, 창틀, 사물함)을 한다
        PROPERTY()
        uint8                  _bUseHeld : 1; ///< 누르고 있다 — 들렸거나 걸렸으면 몸부림이다
        [[maybe_unused]] uint8 _reserved : 6;

        AsymmetricHorrorCommand()
            : _bUseTriggered{ SW_FALSE }
            , _bUseHeld{ SW_FALSE }
            , _reserved{ 0 }
        {
        }

        bool isIdle() const { return _bUseTriggered == SW_FALSE && _bUseHeld == SW_FALSE && _move._x == 0.0f && _move._y == 0.0f; }
    };

    /** @brief 봇의 수치입니다(씬 데이터). */
    REFLECT()
    struct SW_KIT_API AsymmetricHorrorBotRules
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "How far the killer sees in front of it", Min = 0.1, Units = m, Meta = "Shape=None" )
        float32 _sightRange{ 14.0f };
        PROPERTY( Tooltip = "Distance to the killer under which a survivor bot runs away", Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _fleeRange{ 7.0f };
        PROPERTY( Tooltip = "How long the killer remembers a survivor it lost", Min = 0.0, Units = s )
        Duration _memory{ Duration::fromSeconds( 5 ) };
        PROPERTY( Tooltip = "Match steps the killer spends on one generator of its patrol", Min = 1 )
        int32 _patrolSteps{ 180 };
    };

    /**
     * @class AsymmetricHorrorBot
     * @brief 봇 하나가 판 하나의 살인마와 사람이 없는 생존자들을 맡습니다. 살인마의 기억은 디렉터 상태에 실린다(`serializeState`).
     */
    class SW_KIT_API AsymmetricHorrorBot
    {
    public:
        AsymmetricHorrorBot();

        /** @brief 수치를 정하고 살인마의 기억을 비웁니다. */
        void initialize( const AsymmetricHorrorBotRules& settings );
        /** @brief 생존자 @p survivor 의 이번 명령을 정합니다. 움직일 수 없는 생존자는 빈 명령이고, 들렸거나 걸렸으면 몸부림칩니다. */
        AsymmetricHorrorCommand decideSurvivor( const AsymmetricHorrorMatch& match, const AsymmetricHorrorMapLayout& stage, int32 survivor ) const;
        /** @brief 살인마를 한 걸음 움직입니다. */
        void stepKiller( AsymmetricHorrorMatch& inoutMatch, const AsymmetricHorrorMapLayout& stage, float32 deltaTime );
        /** @brief 살인마가 지금 기억하는 생존자의 수입니다(보았거나 들은 뒤 잊기 전까지). */
        int32 getPerceivedCount() const { return static_cast<int32>( _perception.getTargets().size() ); }
        /** @brief 살인마의 기억(감지한 대상)입니다. 다음 걸음의 추격이 읽는다. 수치는 `initialize` 가 넣고, 자극 그릇은 걸음마다 다시 채운다. */
        SW_DECLARE_STATE_IO();

    private:
        /** @brief 빈사 생존자 줍기, 갈고리 걸기, 해치 닫기입니다. 이번 걸음을 썼으면 true 입니다. */
        bool handleDowned( AsymmetricHorrorMatch& inoutMatch, const AsymmetricHorrorMapLayout& stage, float32 deltaTime ) const;
        /** @brief 감지한 생존자를 쫓고 닿으면 공격합니다. 보이는데 닿지 않으면 능력을 씁니다. 쫓을 것이 없으면 false 입니다. */
        bool chase( AsymmetricHorrorMatch& inoutMatch, const AsymmetricHorrorMapLayout& stage, float32 deltaTime ) const;
        /** @brief 발전기를 순서대로 돌며 걷어차고, 곁의 판자를 부숩니다. */
        void patrol( AsymmetricHorrorMatch& inoutMatch, const AsymmetricHorrorMapLayout& stage, float32 deltaTime ) const;

    private:
        AsymmetricHorrorBotRules _settings;
        AIPerception             _perception;
        vector<AIStimulus>       _listStimulus; ///< 걸음마다 비워 다시 쓰는 자극 그릇
    };
} // namespace sw
