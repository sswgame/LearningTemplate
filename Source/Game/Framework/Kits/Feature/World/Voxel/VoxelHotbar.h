/**
 * @file VoxelHotbar.h
 * @brief 아홉 슬롯 핫바입니다. 부순 블록을 모으고, 고른 슬롯의 블록을 놓습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBlockCatalog.h"
#include "Game/Framework/Runtime/Gameplay/QuickSlot/QuickSlotBar.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;

    /** @brief 핫바 슬롯 하나를 읽은 값입니다. 개수가 0이면 빈 슬롯입니다. */
    struct VoxelHotbarSlot
    {
        VoxelBlockIndex _block{ kVoxelAirBlock };
        int32           _count{ 0 };

        bool isEmpty() const { return _count <= 0 || _block == kVoxelAirBlock; }
    };
} // namespace sw

namespace sw
{
    /**
     * @class VoxelHotbar
     * @brief 핫바 전체입니다. 블록을 넣으면 같은 블록이 든 슬롯부터 64개까지 채우고, 남으면 앞쪽 빈 슬롯에 넣습니다. 놓을 때는 고른 슬롯에서 하나씩 꺼냅니다.
     * @details 칸은 공용 퀵슬롯(`QuickSlotBar`)의 아이템 칸(블록 id)이고 개수만 이 형식이 든다. 카탈로그는 빌려 쓰며(`VoxelWorld` 와 같다) 블록 번호 ↔ id 를 바꾼다.
     */
    REFLECT()
    class SW_KIT_API VoxelHotbar
    {
    public:
        REFLECT_BODY();

        static constexpr int32      kSlotCount = 9;
        static constexpr int32      kMaxStack  = 64;
        static constexpr FormatDesc kStateFormat{ "VXHB" };

        VoxelHotbar();

        /** @brief 핫바를 비우고 블록 번호 ↔ id 에 쓸 카탈로그를 빌립니다(핫바보다 오래 산다). */
        void initialize( const VoxelBlockCatalog& catalog );

        /** @brief 블록을 넣습니다. 넣지 못한 개수를 반환하며, 가득 찼을 때 0보다 큽니다. */
        int32 addBlock( VoxelBlockIndex block, int32 count );
        /** @brief 고른 슬롯에서 하나를 꺼냅니다. 비었으면 false 를 반환합니다. */
        [[nodiscard]] bool consumeSelected( VoxelBlockIndex& outBlock );
        void               select( int32 slotIndex );
        /** @brief 휠 입력을 받아 고른 슬롯을 @p offset 만큼 돌립니다. 끝에 닿으면 반대쪽으로 이어집니다. */
        void selectRelative( int32 offset );

        int32           getSelectedIndex() const { return _selectedIndex; }
        VoxelHotbarSlot getSlot( int32 slotIndex ) const;
        VoxelHotbarSlot getSelectedSlot() const { return getSlot( _selectedIndex ); }
        int32           countBlock( VoxelBlockIndex block ) const;

        /**
         * @brief 슬롯마다 블록 id 와 개수, 그리고 고른 슬롯을 씁니다. 핫 리로드와 세이브에 씁니다.
         *        `writeState` 가 쓴 바이트로 상태를 복원합니다. 블록은 id 로 지금 카탈로그 번호에 짝지으므로 카탈로그 순서가 바뀌어도 같은 블록입니다.
         *        판이 다르거나, 카탈로그가 없거나, 지금 카탈로그에 없는 id 이거나, 슬롯이나 개수가 범위 밖이거나 바이트가 손상됐으면 false 를 반환하고 상태는 그대로 둡니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        /** @brief 블록 번호의 id 입니다. 카탈로그가 없거나 모르는 번호면 빈 이름입니다. */
        hashed_string findBlockID( VoxelBlockIndex block ) const;

    private:
        PROPERTY( CustomState )
        QuickSlotBar _bar;
        PROPERTY( CustomState )
        int32                    _arrCount[kSlotCount];
        const VoxelBlockCatalog* _pCatalog;
        PROPERTY( RuntimeState, Min = 0 )
        int32 _selectedIndex{ 0 }; ///< 위 끝(칸 수)은 열린 경계라 손 본문이 본다
    };
} // namespace sw
