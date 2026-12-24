/**
 * @file JobTree.h
 * @brief 직업 트리입니다(메이플 · 던파 전직, 옥토패스 주직업 + 부직업). 선행 직업의 레벨 조건을 데이터로 적습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Gameplay/Progression/LiveProgress.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 직업 하나를 여는 선행 조건입니다. */
    REFLECT()
    struct SW_GAME_API JobRequirement
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _job{};
        PROPERTY( Min = 1 )
        int32 _level{ 1 };
    };
} // namespace sw

namespace sw
{
    /** @brief 직업 하나입니다. 선행 조건이 없으면 처음부터 고를 수 있습니다. */
    REFLECT()
    struct SW_GAME_API JobDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        vector<JobRequirement> _listRequire{};
    };
} // namespace sw

namespace sw
{
    /** @brief `JobTree` 의 데이터입니다. */
    REFLECT()
    struct SW_GAME_API JobTreeRules
    {
        REFLECT_BODY();

        PROPERTY()
        vector<JobDef> _listJob{};

        const JobDef* findJob( const hashed_string& id ) const;
    };
} // namespace sw

namespace sw
{
    /** @brief 캐릭터 하나의 직업 레벨과 주 · 부직업입니다. */
    REFLECT()
    class SW_GAME_API JobTree
    {
    public:
        REFLECT_BODY();

        /** @brief 직업별 레벨 @p listLevel 이 조건을 모두 채우는지입니다(JRPG 전직과 함께 씁니다). */
        static bool isMet( const vector<JobRequirement>& listRequire, const vector<NamedCount>& listLevel );

        /** @brief 주직업을 바꿉니다. 모르는 직업 · 조건 미달 · 부직업과 같으면 false 입니다. */
        [[nodiscard]] bool setMain( const JobTreeRules& rules, const hashed_string& jobID );
        /** @brief 부직업을 정합니다. 주직업과 같을 수 없습니다. */
        [[nodiscard]] bool setSub( const JobTreeRules& rules, const hashed_string& jobID );
        /** @brief 지금 주직업의 레벨을 올립니다(주직업이 없으면 아무것도 하지 않는다). */
        void addLevel( int32 levels );

        int32                getLevel( const hashed_string& jobID ) const { return NamedCount::get( _listLevel, jobID ); }
        const hashed_string& getMain() const { return _main; }
        const hashed_string& getSub() const { return _sub; }

    private:
        bool canTake( const JobTreeRules& rules, const hashed_string& jobID ) const;

    private:
        PROPERTY( RuntimeState )
        vector<NamedCount> _listLevel{};
        PROPERTY( RuntimeState )
        hashed_string _main{};
        PROPERTY( RuntimeState )
        hashed_string _sub{};
    };
} // namespace sw
