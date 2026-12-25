/**
 * @file VoxelSignal.h
 * @brief 플레이어가 놓는 신호 회로입니다. 스위치 · 전선 · 감지기 · 피스톤이며, 논리는 `Gimmick` 회로로 계산합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBlockCatalog.h"

namespace sw
{
    class VoxelWorld;

    /** @brief 회로 블록의 번호입니다. 켜짐 · 꺼짐이 서로 다른 블록이라 상태는 월드 블록에 남습니다. */
    struct VoxelSignalBlocks
    {
        VoxelBlockIndex _leverOff{ kVoxelAirBlock };
        VoxelBlockIndex _leverOn{ kVoxelAirBlock };
        VoxelBlockIndex _wire{ kVoxelAirBlock };
        VoxelBlockIndex _wireOn{ kVoxelAirBlock };
        VoxelBlockIndex _piston{ kVoxelAirBlock };
        VoxelBlockIndex _pistonOn{ kVoxelAirBlock };
        VoxelBlockIndex _sensor{ kVoxelAirBlock }; ///< 위에 서 있는 동안 켜지는 감지기(발판)
    };

    /**
     * @class VoxelSignal
     * @brief 놓인 회로 블록의 좌표를 들고, 걸음마다 이웃 관계에서 `Gimmick` 회로(스위치 · 감지기 = Trigger, 전선 묶음 = Or)를 만들어 값을 정합니다.
     * @details 끈끈이 피스톤은 켜지면 위의 블록을 한 칸 밀어 올리고 꺼지면 당깁니다. 언리얼 · 마인크래프트처럼 신호에 감쇠나 지연은 두지 않습니다.
     */
    class SW_KIT_API VoxelSignal
    {
    public:
        static constexpr StateFormatDesc kStateFormat{ "VXSG" };

        VoxelSignal();

        /** @brief 카탈로그의 `signal` 속성에서 블록 번호를 모읍니다. 그 전에는 회로가 없습니다. */
        void setBlocks( const VoxelBlockCatalog& catalog );
        /** @brief 사람이 손대면 바뀌는 블록(스위치 켜짐 ↔ 꺼짐)입니다. 그런 블록이 아니면 비어 있습니다. */
        static optional<VoxelBlockIndex> findToggled( const VoxelBlockCatalog& catalog, VoxelBlockIndex block );
        /** @brief 바뀐 칸이 회로 블록이면 목록에 넣고, 아니면 뺍니다. */
        void notifyEdit( const VoxelWorld& world, const VoxelCoord& coord );
        /** @brief 월드를 통째로 바꾼(섬 불러오기) 뒤 @p world 의 저장본에서 회로 칸을 다시 모읍니다. 섬 바이트에는 회로 칸이 없다 — 모으지 않으면 다시 손댈 때까지 회로가 돌지 않는다. */
        void collectCells( const VoxelWorld& world );
        /**
         * @brief 회로를 한 번 계산해 전선 · 피스톤 블록을 바꿉니다. @p feetCell 은 서 있는 몸의 발 칸입니다(감지기).
         * @details 걸음이 읽는 것(칸 · 블록 · 감지기 위의 발 · 피스톤 위 두 칸)이 앞 걸음과 같으면 결과도 같아 회로를 다시 만들지 않습니다.
         *          피스톤은 단단하고 부술 수 있는 블록만 옮깁니다(기반암 · 유체는 밀리지 않는다, 마인크래프트의 밀 수 없는 블록).
         * @param outListMoved 피스톤이 블록을 옮겨 바뀐 칸입니다. 부르는 쪽이 다른 규칙(유체)에 알립니다.
         */
        void step( VoxelWorld& world, const VoxelCoord& feetCell, vector<VoxelCoord>& outListMoved );
        /** @brief 마지막 걸음에 켜져 있던 스위치 · 감지기 · 전선 · 피스톤 수입니다. */
        uint32 getPoweredCount() const { return _poweredCount; }
        void   clear();

        /** @brief 회로 칸의 좌표를 씁니다. */
        SW_DECLARE_STATE_IO();

    private:
        bool isSignalBlock( VoxelBlockIndex block ) const;
        bool isMovable( VoxelBlockIndex block ) const { return block < _listMovable.size() && _listMovable[block] != 0; }
        /** @brief 이번 걸음이 읽을 값을 `_listStepBlock` · `_listStepInput` 에 모읍니다. */
        void collectStepInputs( const VoxelWorld& world, const VoxelCoord& feetCell );

    private:
        VoxelSignalBlocks       _blocks;
        vector<VoxelCoord>      _listCell;
        vector<uint8>           _listMovable;   ///< 블록 번호 → 피스톤이 옮길 수 있다(단단하고 부술 수 있다)
        vector<VoxelBlockIndex> _listStepBlock; ///< 칸마다 읽은 블록(걸음 그릇)
        vector<int32>           _listStepInput; ///< 이번 걸음이 읽은 값(걸음 그릇)
        vector<int32>           _listLastInput; ///< 마지막으로 계산한 걸음이 읽은 값. 같으면 건너뛴다
        vector<size_t>          _listStepOrder; ///< 좌표 순으로 줄 세운 칸 번호(이웃 찾기)
        uint32                  _poweredCount;
        uint8                   _bEvaluated : 1; ///< `_listLastInput` 으로 계산한 적이 있다
        [[maybe_unused]] uint8  _reserved   : 7;
    };
} // namespace sw
