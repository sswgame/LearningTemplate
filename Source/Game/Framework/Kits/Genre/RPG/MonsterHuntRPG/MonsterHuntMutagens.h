/**
 * @file MonsterHuntMutagens.h
 * @brief 강화와 변이 슬롯을 다룹니다. 스킬 슬롯 그룹(레벨로 열림)마다 변이원 슬롯이 하나 있고, 같은 그룹에 색이 맞는 스킬이 있을 때마다 변이원 보너스가 오릅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class StatBlock;
    class MonsterHuntCatalog;

    /** @brief 슬롯에 끼우기 결과입니다. */
    ENUM()
    enum class MonsterHuntSlotResult : uint8
    {
        Ok = 0,
        InvalidSlot,
        Locked,          ///< 레벨이 모자라 그룹이 닫혀 있다
        AlreadyEquipped, ///< 그 스킬은 다른 슬롯에 있다
        UnknownMutagen,
    };

    /**
     * @class MonsterHuntMutagens
     * @brief 그룹 배치는 카탈로그의 `<SlotGroup>` 순서입니다. 스킬을 배웠는지(랭크)는 게임이 `SkillTreeState` 로 확인하고 끼웁니다. 이 클래스는 슬롯과 색만 봅니다.
     *        레벨이 내려가 그룹이 닫혀도 끼운 것은 남지만 능력치에는 들어가지 않습니다.
     */
    REFLECT( Abstract )
    class SW_KIT_API MonsterHuntMutagens
    {
    public:
        REFLECT_BODY();

        /** @brief 카탈로그의 슬롯 그룹대로 빈 슬롯을 만듭니다(카탈로그를 빌립니다). */
        MonsterHuntMutagens( const MonsterHuntCatalog& catalog, int32 characterLevel );

        void                  setCharacterLevel( int32 characterLevel ) { _characterLevel = characterLevel; }
        MonsterHuntSlotResult equipSkill( int32 group, int32 slot, const hashed_string& skillID );
        MonsterHuntSlotResult equipMutagen( int32 group, const hashed_string& mutagenID );
        void                  clearSlot( int32 group, int32 slot );

        int32         getGroupCount() const { return static_cast<int32>( _listGroup.size() ); }
        hashed_string getSkill( int32 group, int32 slot ) const;
        hashed_string getMutagen( int32 group ) const;
        /** @brief 그 그룹에서 변이원과 색이 맞는 스킬 수를 반환합니다. */
        int32 countMatches( int32 group ) const;
        /** @brief 열린 그룹의 변이원 능력치(기본 값에 맞은 스킬 수 × 맞춤 값을 더한 것)를 더합니다. */
        void addStats( StatBlock& inoutStats ) const;
        /** @brief 열린 슬롯에 끼운 스킬(능동 스킬 목록)을 반환합니다. */
        void collectEquippedSkills( vector<hashed_string>& outListSkill ) const;
        /**
         * @brief 캐릭터 레벨과 그룹마다 끼운 스킬과 변이원을 씁니다. 카탈로그(그룹 구성)는 싣지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 그룹이나 슬롯 수가 지금과 다르거나 모르는 변이원이거나 같은 스킬이 두 슬롯에 있거나 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

        /** @brief 그룹 하나에 끼운 스킬(슬롯 순서, 빈 슬롯은 빈 이름)과 변이원입니다(리플렉션 상태 칸의 원소). */
        REFLECT()
        struct Group
        {
            REFLECT_BODY();

            PROPERTY()
            vector<hashed_string> _listSkill{};
            PROPERTY()
            hashed_string _mutagenID{};
        };

    private:
        friend struct MonsterHuntMutagensTestAccess; ///< 테스트만 비공개 멤버를 본다

        bool isValidSlot( int32 group, int32 slot ) const;
        bool isGroupOpen( int32 group ) const;

    private:
        PROPERTY( RuntimeState )
        vector<Group>             _listGroup{};
        const MonsterHuntCatalog* _pCatalog;
        PROPERTY( RuntimeState )
        int32 _characterLevel{ 1 };
    };
} // namespace sw
