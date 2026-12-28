/**
 * @file AssetWriter.h
 * @brief 에디터가 콘텐츠 · 설정 파일을 쓰는 문 하나입니다 — 읽기 전용(버전 관리가 잠그지 않은 파일)과 밖에서 바뀐 파일을 확인한 뒤에만 쓰는 경로를 연다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw::editor
{
    /** @brief 확인을 거치는 동작입니다 — 알림 제목이 고른다. */
    ENUM()
    enum class AssetWriteType : uint8
    {
        Save,   ///< 씬 · 문서 · 명령의 저장
        Move,   ///< 옮기기 · 이름 바꾸기(옮기는 파일과 고칠 참조 파일)
        Delete, ///< 휴지통 · 삭제
    };

    /**
     * @brief 쓰기 하나의 결과입니다. 거절(`Refused`)은 문이 이미 경고 로그와 알림으로 알렸으므로 부르는 쪽은 `Failed` 에서만 오류를 남긴다.
     * @details bool 하나로 돌려주던 때는 거절과 쓰기 실패를 가르지 못해 부르는 자리마다 거절에도 오류를 한 번 더 찍었다. 언리얼 `ESavePackageResult`(Success · Canceled · Error)와 같은 세 갈래다.
     */
    enum class [[nodiscard]] AssetWriteResult : uint8
    {
        Written, ///< 썼고 쓴 내용이 새 기준이다
        Refused, ///< 확인(읽기 전용 · 밖에서 바뀜)이 막았다. 파일은 그대로이고 경고는 이미 남았다
        Failed,  ///< 확인은 지났는데 폴더를 만들거나 쓰지 못했다. 파일은 그대로이고 부르는 쪽이 오류를 남긴다
    };

    /**
     * @class AssetFileExpectation
     * @brief 파일을 쓰는 되돌리기 단계가 쓰기 전에 기대하는 디스크 상태입니다(`AssetWriter::replaceText`). "이 글의 파일이 있다" 와 "없던 자리" 를 형식으로 가른다.
     * @details 기대 글만 받던 때는 파일이 없으면 확인을 통과시켜, 옮기거나 지운 에셋을 Ctrl+Z 가 옛 자리에 되살렸다(같은 GUID 가 두 벌). 없는 파일은 "있음" 기대에 맞지 않는다.
     */
    class AssetFileExpectation final
    {
    public:
        /** @brief 파일이 있고 글이 @p text 그대로여야 합니다. */
        static AssetFileExpectation existingText( string_view text ) { return AssetFileExpectation{ string{ text }, true }; }
        /** @brief 파일이 없어야 합니다(만드는 단계). */
        static AssetFileExpectation absent() { return AssetFileExpectation{ string{}, false }; }

        /** @brief 파일이 있어야 하면 true 입니다. */
        bool          isFileRequired() const { return _bFileRequired == SW_TRUE; }
        const string& getText() const { return _text; }

    private:
        AssetFileExpectation( string text, bool bFileRequired )
            : _text{ std::move( text ) }
            , _bFileRequired{ static_cast<uint8>( bFileRequired ? SW_TRUE : SW_FALSE ) }
        {
        }

    private:
        string _text;
        uint8  _bFileRequired : 1;
    };

    /**
     * @class AssetReadBaseline
     * @brief 파일을 읽기 **앞에** 잰 디스크 내용입니다. 읽고 나서 `AssetWriter::acceptRead` 에 넘기면 저장 문의 기준이 된다.
     * @details 읽은 뒤에 재면 읽기와 재기 사이의 바깥 쓰기가 기준에 들어 다음 저장이 그 쓰기를 알리지 않고 덮는다. 그래서 문은 경로가 아니라 이 값만 받는다.
     *          앞에 재면 그 사이의 바깥 쓰기는 "밖에서 바뀜" 으로 드러난다(읽은 내용이 이미 새것이어도 첫 저장이 한 번 묻고 끝난다).
     */
    class SW_EDITOR_API AssetReadBaseline final
    {
    public:
        /** @brief 지금 디스크의 @p path 를 잽니다. 없거나 읽지 못하는 파일은 기준이 없다(0). */
        explicit AssetReadBaseline( const DiskPath& path );
        /** @brief 앞선 에디터 인스턴스가 맡긴 기준(`AssetWriter::getBaselineHash`)을 되살립니다. */
        AssetReadBaseline( DiskPath path, uint64 storedHash );

        const DiskPath& getPath() const { return _path; }
        uint64          getHash() const { return _hash; }

    private:
        DiskPath _path;
        uint64   _hash; ///< 내용 해시. 0 은 기준 없음이다
    };

    /**
     * @brief 쓰기 문을 만드는 쪽이 덮을 파일의 기준을 두는지 밝히는 값입니다. 생성자의 필수 인자라, 읽고 고쳐 쓰면서 기준을 빠뜨린 자리가 빈 생성자 뒤에 숨지 않는다.
     */
    ENUM()
    enum class AssetWriteBaseline : uint8
    {
        Captured, ///< 읽어서 고친 파일을 쓴다. 읽기 앞에 잰 값을 `acceptRead` 에 넘기거나 `readText` · `captureLoaded` 를 부른다
        None,     ///< 읽지 않고 새로 만드는 산출물 · 내보내기 · 이름 붙인 프리셋이다. 읽기 전용만 본다
    };

    /**
     * @class AssetWriter
     * @brief 연(읽은) 파일의 디스크 내용을 기준으로 들고, 쓸 때 그 기준과 읽기 전용을 확인합니다. 문서 패널이 하나 쥐고(`EditorDocumentPanelBase`), 읽고 고쳐 쓰는 명령은 지역 값으로 쓴다.
     * @details 에셋 id 를 푼 경로(`DiskPath`)는 쓰는 함수(`FileUtil::write*` · `saveToFile`)에 들어가지 않고 이 문이 `AbsolutePath` 로 연다(`AssetWriteKey`) — 확인을 빠뜨린 쓰기가 컴파일되지 않는다.
     *          모든 저장 경로가 이 확인을 거치므로 읽기 전용 · 외부 변경 · 폴더 생성 검사를 빠뜨릴 수 없다.
     *          읽기 전용. git LFS lockable 은 잠근 사람 사본만 쓰기 가능으로 두므로 남이 잠근 파일은 이 사본에서 읽기 전용이다. 자동 체크아웃은 두지 않는다(`EditorSourceControlSubsystem` 머리말).
     *          밖에서 바뀜. 기준과 다른 파일의 첫 저장은 거절하고 알리며, 그 뒤 같은 디스크 내용에 대한 저장은 고른 것으로 보고 덮는다. 기준이 없는 파일(새 자리)은 막지 않는다.
     *          언리얼은 저장 전 `PromptForCheckoutAndSave` 하나를, 유니티는 `AssetModificationProcessor.OnWillSaveAssets` 하나를 모든 저장이 지나고, Godot 은 디스크의 파일이 바뀌었는지 묻는다.
     */
    class SW_EDITOR_API AssetWriter
    {
    public:
        explicit AssetWriter( AssetWriteBaseline baseline );

        /** @brief @p path(파일, 또는 폴더면 그 아래 모든 파일)에서 처음 만난 읽기 전용 파일의 경로입니다. 없거나 모두 쓸 수 있으면 빈 값입니다. */
        [[nodiscard]] static optional<string> findReadOnlyAtOrUnder( const DiskPath& path );
        /**
         * @brief @p path 에 읽기 전용 파일이 있으면 알림 · 경고 로그를 남기고 true 입니다(부르는 쪽은 아무것도 쓰지 않고 실패한다).
         * @details 쓰기 실패 로그만으로는 "먼저 잠가야 한다" 는 사실이 드러나지 않는다 — 그래서 실패 대신 이유를 알린다.
         */
        [[nodiscard]] static bool warnIfReadOnly( const DiskPath& path, AssetWriteType type );

        /**
         * @brief 새 파일만 만드는 쓰기(다른 이름 저장)가 @p path 를 써도 되는지 봅니다. 그 자리에 파일이 있으면 알림 · 경고 로그를 남기고 false 입니다.
         * @details 덮어쓰기는 읽어 온 문서에만 한다. 유니티 `AssetDatabase.GenerateUniqueAssetPath` · 언리얼 Save As 가 있는 에셋을 말없이 덮지 않는 것과 같은 자리다.
         */
        [[nodiscard]] static bool validateCreate( const DiskPath& path );

        /** @brief 읽기 앞에 잰 @p baseline 을 그 파일의 기준으로 받습니다. 읽기에 성공한 뒤에 부른다. 읽지 못한 문서를 기준으로 두면 그 파일을 덮는 저장을 막지 못한다. */
        void acceptRead( const AssetReadBaseline& baseline );
        /** @brief 이 문을 지나지 않고 방금 쓴(되돌린) @p path 의 디스크 내용을 기준으로 적습니다. 없는 파일의 기준은 지웁니다. 읽은 파일은 `acceptRead` 가 받는다. */
        void captureWritten( const DiskPath& path );
        /** @brief @p path 의 기준 해시입니다. 기준이 없으면 0 입니다(다음 에디터 인스턴스에 맡긴다 — `AssetReadBaseline`). */
        [[nodiscard]] uint64 getBaselineHash( const DiskPath& path ) const;
        /** @brief @p path 의 지금 디스크 내용을 기준으로 적습니다(읽은 직후). 없는 파일의 기준은 지웁니다. */
        void capture( const DiskPath& path );
        /**
         * @brief 엔진 객체가 이미 읽은 파일의 기준을 그 객체가 적어 둔 내용 해시 @p contentHash 로 적습니다(`ContentHash::computeBytesHash`, 지형의 높이장 · 가중치). 0 이면 기준을 지웁니다.
         * @details 저장할 때 디스크를 새로 재면 읽은 뒤 밖에서 바뀐 내용이 기준이 되어 말없이 덮인다. 같은 해시를 다시 적으면 거절한 기억이 남아 다음 저장이 덮어쓴다.
         */
        void captureLoaded( const DiskPath& path, uint64 contentHash );
        /** @brief @p path 의 글을 읽고 그 내용을 기준으로 적습니다 — 읽고 고쳐 쓰는 명령의 앞 절반입니다. */
        [[nodiscard]] bool readText( const DiskPath& path, string& outText );
        /** @brief @p path 가 기준과 다른 내용이면 true 입니다(밖에서 바뀜). 기준이 없거나 파일이 없으면 false 입니다 — 알리지 않는다. */
        [[nodiscard]] bool isChangedOnDisk( const DiskPath& path ) const;

        /** @brief @p path 하나를 써도 되는지 봅니다(`validateSave( span )`). */
        [[nodiscard]] bool validateSave( const DiskPath& path );
        /**
         * @brief @p paths 를 모두 써도 되는지 봅니다(여러 파일을 쓰는 저장은 첫 파일을 쓰기 전에 부른다). 안 되면 알림 · 경고 로그를 남기고 false 입니다.
         * @return 써도 되면 true 입니다. 밖에서 바뀌어 거절한 내용 그대로 다시 물으면 true 입니다.
         */
        [[nodiscard]] bool validateSave( span<const DiskPath> paths );

        /** @brief 확인을 지나면 부모 폴더를 만들고 @p text 를 원자적으로 쓴 뒤 그 내용을 새 기준으로 적습니다. 지면 파일은 그대로입니다. */
        [[nodiscard]] AssetWriteResult writeText( const DiskPath& path, string_view text );
        /** @brief `writeText` 의 바이트 판입니다. */
        [[nodiscard]] AssetWriteResult writeBytes( const DiskPath& path, span<const uint8> bytes );
        /** @brief 에셋 @p asset 을 `saveToFile( AbsolutePath )` 로 씁니다(`save`). */
        template <typename TAsset>
        [[nodiscard]] AssetWriteResult saveAsset( const DiskPath& path, const TAsset& asset )
        {
            return save( path, [&asset]( const AbsolutePath& writable )
            { return asset.saveToFile( writable ); } );
        }
        /**
         * @brief 디스크가 @p expected 그대로일 때만 @p text 를 씁니다 — 파일을 쓰는 되돌리기 · 다시 하기 단계가 부른다.
         * @details 그 사이 다른 편집기 · 체크아웃이 고친 파일, 옮기거나 지운 파일을 되돌리기가 말없이 덮거나 되살리던 자리다. 다르면 알리고 `Refused` 다(파일은 그대로).
         */
        [[nodiscard]] static AssetWriteResult replaceText( const DiskPath& path, const AssetFileExpectation& expected, string_view text );
        /** @brief `writeText` 와 같은 길로, 쓰기를 @p saveTo( AbsolutePath ) -> bool(에셋의 `saveToFile`)에 맡깁니다. 받은 경로를 들고 나가지 않는다. */
        template <typename Func>
        [[nodiscard]] AssetWriteResult save( const DiskPath& path, Func&& saveTo )
        {
            const AssetWriteResult written = writeThrough( path, saveTo );
            // shortcut: 쓰기와 재기 사이의 바깥 쓰기는 기준에 든다(에셋이 직접 써서 쓴 바이트를 모른다). `saveToFile` 이 쓴 글을 돌려주게 되면 `writeText` 처럼 그 해시를 적는다.
            if ( written == AssetWriteResult::Written )
                captureWritten( path );
            return written;
        }

    private:
        struct Entry
        {
            string _key;              ///< 경로의 `PathUtil::makeComparableDiskPath` 글(찾을 때 항목마다 접지 않는다)
            uint64 _hash{ 0 };        ///< 읽은(쓴) 때의 내용
            uint64 _refusedHash{ 0 }; ///< 거절하며 알린 디스크 내용. 같은 내용이면 다음 저장은 덮어쓴다
        };
        /** @brief 기준과 다른 디스크 내용입니다(`findDiskChange`). */
        struct DiskChange
        {
            size_t           _entryIndex{ 0 }; ///< `_entries` 의 그 항목
            expected<uint64> _hash;            ///< 디스크 내용의 해시. 읽지 못하면 오류(바뀐 것으로 본다)
        };

        /** @brief `save` 의 앞 절반입니다. 확인을 지나면 @p saveTo 로 쓴다. 기준은 부르는 쪽이 적는다. */
        template <typename Func>
        [[nodiscard]] AssetWriteResult writeThrough( const DiskPath& path, Func& saveTo )
        {
            AbsolutePath           writable;
            const AssetWriteResult begun = beginWrite( path, writable );
            if ( begun != AssetWriteResult::Written )
                return begun;
            return saveTo( writable ) ? AssetWriteResult::Written : AssetWriteResult::Failed;
        }

        const Entry* find( string_view path ) const;
        Entry*       find( string_view path );
        void         setBaseline( const DiskPath& path, uint64 hash );
        /** @brief @p path 가 기준과 다르면 그 항목과 디스크 해시입니다. 기준이 없거나 파일이 없거나 그대로면 빈 값입니다. 바뀜 판정은 이것 하나다. */
        [[nodiscard]] optional<DiskChange> findDiskChange( const DiskPath& path ) const;
        /** @brief 밖에서 바뀐 파일이면 알리고 false 입니다. */
        [[nodiscard]] bool validateUnchanged( const DiskPath& path );
        /** @brief 확인을 지나고 부모 폴더를 만들면 `Written` 이고 @p outWritable 이 쓰는 경로입니다. */
        [[nodiscard]] AssetWriteResult beginWrite( const DiskPath& path, AbsolutePath& outWritable );

    private:
        vector<Entry> _entries;
    };
} // namespace sw::editor
