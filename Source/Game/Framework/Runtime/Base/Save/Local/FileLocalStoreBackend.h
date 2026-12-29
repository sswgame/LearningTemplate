/**
 * @file FileLocalStoreBackend.h
 * @brief 파일 로컬 저장 백엔드입니다. 슬롯 `save/slot0` 은 `<루트>/save/slot0.swls` 파일이 됩니다.
 *        쓰기는 `FileUtil::writeFile` 의 `FileUtil::WriteParams::SyncMode::Durable`(같은 폴더 임시 파일에 쓰고 fsync 뒤 이름 바꾸기)이라 전원이 나가도 결과는 옛 것이거나 새 것입니다.
 * @details 끊긴 쓰기가 남긴 임시는 프로세스 파일 세션의 회수가 지운다(`FileSession`). 그래도 깨진 파일(장치 결함)은 봉투 체크섬이 Corrupt 로 잡고,
 *          쓰기마다 남긴 직전 세대(`<슬롯>.swls.prev`)로 돌아가 읽는다(`readPreviousSlot`).
 *          직전 세대는 바꿔 끼우기 전에 지금 파일을 복사해 둔다. 직전 세대는 fsync 하지 않는다 — 지금 파일이 이미 Durable 로 쓰였다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Path/AbsolutePath.h"

#include "Game/Framework/Runtime/Base/Save/Local/ILocalStoreBackend.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class FileLocalStoreBackend
     * @brief 파일 바닥입니다(`ThreadedLocalStore` 의 스레드에서만 불린다).
     */
    REFLECT( DevReflect )
    class SW_GAME_API FileLocalStoreBackend final : public ILocalStoreBackend
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr const utf8* kSlotExtension = ".swls";
        /** @brief 직전 세대 파일의 뒷이름입니다(`<슬롯>.swls.prev`). 나열(`listSlots`)은 확장자가 달라 보지 않는다. */
        static constexpr const utf8* kPreviousGenerationSuffix = ".prev";

        /** @brief @p rootFolder(`LocalStoreLocation::resolveDiskPath` 가 낸 경로)를 만듭니다. */
        explicit FileLocalStoreBackend( const AbsolutePath& rootFolder );

        LocalStoreResult readSlot( const string& slot, vector<uint8>& outEnvelopeBytes ) override;
        LocalStoreResult readPreviousSlot( const string& slot, vector<uint8>& outEnvelopeBytes ) override;
        LocalStoreResult writeSlot( const string& slot, const vector<uint8>& envelopeBytes ) override;
        LocalStoreResult eraseSlot( const string& slot ) override;
        LocalStoreResult listSlots( const string& groupPrefix, vector<LocalSlotEntry>& outListSlotInfo ) override;

    private:
        FUNCTION( TestCallable )
        AbsolutePath makeSlotPath( const string& slot ) const;

    private:
        AbsolutePath _rootFolder;
    };
} // namespace sw
