#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Base/Save/SaveGameSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kSaveGameField{};
        template <>
        constexpr PrivateField<&SaveGameSubsystem::_writtenSlotCount> kSaveGameField<struct WrittenSlotCount>{};
        template <>
        constexpr PrivateField<&SaveGameSubsystem::_loadedSlotCount> kSaveGameField<struct LoadedSlotCount>{};
    } // namespace

    /**
     * @struct SaveGameDevEntries
     * @brief `SaveGameSubsystem` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct SaveGameDevEntries final : DevEntryExtension<SaveGameDevEntries, SaveGameSubsystem>
    {
        REFLECT_BODY();

        /**
         * @brief 성공한 슬롯 쓰기 수 · 읽기(복원까지) 수입니다. 로컬 저장소의 완료(디스크 워커)와 씬 로드의 끝을 따라 오르므로 벽시계 감시 값이다 — 프레임 · 게임 초 시한의 대기는 시나리오 읽기 오류다.
         * @details 필드의 `PROPERTY( Watch )` 는 시계를 적지 못해(`Clock` 은 FUNCTION 의 키다) 함수로 올린다. 활동 수는 없다(요청 하나가 곧 끝이다).
         */
        FUNCTION( WallWatch = "Save.Written", Tooltip = "Game state save slots written successfully by the running game" )
        uint32 getWrittenSlotCount() const { return kSaveGameField<WrittenSlotCount>.read( getTarget() ); }
        FUNCTION( WallWatch = "Save.Loaded", Tooltip = "Game state save slots read and restored successfully by the running game" )
        uint32 getLoadedSlotCount() const { return kSaveGameField<LoadedSlotCount>.read( getTarget() ); }
    };
} // namespace sw

#include "SaveGameDevEntries.cpp.gen.inl"
