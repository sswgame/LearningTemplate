/**
 * @file ReflectedXMLFile.h
 * @brief 리플렉션 desc 하나를 XML 파일로 읽고(에셋 id) 씁니다(디스크 경로 - `AssetPaths::toDiskPath` 로 푼 것). 데이터 에셋 로더(`loadAsset` — 읽고 `validate` 로 검사)도 여기 있습니다.
 *
 * [왜 있는가]
 * 에셋들(`RenderPipelineAsset`(묶음 `RenderFeatureDesc` 포함) · `NetEmulationPresetTable`)이 "리플렉션 desc 하나를 에셋 상대 경로의 XML 로 오간다" 는
 * 같은 일을 합니다: `findType<Desc>()` · 널 검사 · 경로 해석 · `XMLSerializer` 호출 · 실패 로그. 둘이 따로 들면 한쪽만 고쳐
 * 다른 쪽이 조용히 다르게 동작합니다.
 *
 * [왜 여기인가]
 * 렌더러와 무관한 일이라 직렬화에 둡니다. `Content/AssetPaths.h` 는 어느 층에서든 쓸 수 있는 경로 헬퍼입니다(층 표의
 * 예외). 언리얼 `FJsonObjectConverter` 가 Core 의 직렬화에 있는 것과 같은 자리입니다.
 */
#pragma once
#include "Core/Base/ReadResult.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/CoreFwd.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Data/Content/AssetID.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include <type_traits>

namespace sw
{
    /**
     * @struct ReflectedXMLReadParams
     * @brief 데이터 에셋 읽기가 종류마다 더 받는 것입니다. 빈 값이면 아무것도 하지 않는다.
     * @details 언리얼 `UObject::PostLoad` · 유니티 `ISerializationCallbackReceiver` 처럼 종류가 몸통을 다시 쓰지 않고 읽기 한 단계에만 끼어든다.
     */
    struct ReflectedXMLReadParams
    {
        /** @brief 합친 글을 읽기 전에 한 번 더 펼치는 함수입니다(같은 글 안의 부모 — `AudioEventLibrary` 프리셋). 펼칠 것이 없으면 @p outText 를 비운 채 true, 틀리면 오류를 남기고 false 입니다. */
        using ComposedTextTransform = bool ( * )( string_view composedText, string_view sourceName, string& outText );

        string*               _pOutBaseID{ nullptr }; ///< 읽은 원문의 `_base`(펼치면 지워지는 표시 — 저장이 부모와의 차이로 쓰려고 든다). 실패하면 부르기 전 값 그대로다
        ComposedTextTransform _pTransform{ nullptr }; ///< 합친 글을 읽기 전에 펼치는 함수
        bool                  _bSnapshot{ false };    ///< 되돌리기 스냅샷이다(`restoreAssetFromSnapshotText` 만 켠다) — 빈 필수 칸 · 범위 밖 값은 고치던 값이라 그대로 읽는다
    };

    /** @brief `ReflectedXMLFile::finishAsset` 이 종류의 검사 · 읽은 뒤 단계가 있는지 묻는 형식 특성입니다. 템플릿이 쓰므로 헤더에 둔다. */
    namespace internal
    {
        template <typename TAsset, typename = void>
        struct HasValidate : std::false_type
        {
        };
        template <typename TAsset>
        struct HasValidate<TAsset, std::void_t<decltype( std::declval<const TAsset&>().validate( std::declval<ValidationContext&>() ) )>> : std::true_type
        {
        };
        template <typename TAsset, typename = void>
        struct HasPostLoad : std::false_type
        {
        };
        template <typename TAsset>
        struct HasPostLoad<TAsset, std::void_t<decltype( std::declval<TAsset&>().postLoad( string_view{} ) )>> : std::true_type
        {
        };
        template <typename TAsset, typename = void>
        struct HasAssetType : std::false_type
        {
        };
        template <typename TAsset>
        struct HasAssetType<TAsset, std::void_t<decltype( TAsset::kAssetType )>> : std::true_type
        {
        };
        /** @brief 에셋 종류(`kAssetType`)이거나 검사 · 읽은 뒤 단계가 있는 형식입니다. 이 형식은 `loadAsset*` 로만 읽는다(`loadDesc*` 가 컴파일을 막는다). */
        template <typename TDesc>
        constexpr bool kIsDataAsset = HasAssetType<TDesc>::value || HasValidate<TDesc>::value || HasPostLoad<TDesc>::value;
    } // namespace internal

    /**
     * @struct ReflectedXMLFile
     * @brief 리플렉션 desc 를 XML 로 읽고(에셋 id) 씁니다(디스크 경로).
     */
    struct SW_API ReflectedXMLFile
    {
        /**
         * @brief 리플렉션 desc 를 XML 에서 읽습니다.
         * @param assetID 에셋 id (`engine/pipelines/forward/forward_pipeline.xml` 등).
         * @param outDesc 읽어 채울 desc. 실패하면 부르기 전 값 그대로입니다(새 desc 에 읽고 다 읽었을 때만 옮긴다 — `readStaged`).
         * @return 성공 여부. TypeInfo 가 없거나(리플렉션 생성 누락) 파일을 못 읽으면 false.
         * @details 실패 로그는 이 함수가 남깁니다. 부르는 쪽마다 다른 문장을 적으면 무엇이 실패했는지
         *          로그만 보고는 알 수 없습니다. 타입 이름을 함께 찍으므로 어느 에셋인지 드러납니다.
         *          데이터 에셋(`kAssetType` · `validate` · `postLoad` 가 있는 형식)은 컴파일되지 않는다. 종류가 `loadDesc( …, *this )` 뒤에 읽은 뒤 단계를 손으로 이어 쓰면
         *          검사를 건너뛰는 입구와 반쯤 찬 에셋이 생긴다(`finishLoad` 사본). 데이터 에셋은 `loadAsset` 이나 `ReflectedXMLAsset` 으로 읽는다.
         */
        template <typename DescType>
        [[nodiscard]] static bool loadDesc( const AssetID& assetID, DescType& outDesc, const ReflectedXMLReadParams& params = {} )
        {
            static_assert( internal::kIsDataAsset<DescType> == false, "a data asset (kAssetType, validate or postLoad) reads through loadAsset or ReflectedXMLAsset" );
            return readStaged( outDesc, params, [&assetID]( DescType& staged, const ReflectedXMLReadParams& stagedParams )
            { return loadDescInternal( assetID, &staged, DescType::StaticType(), stagedParams ); } );
        }

        /**
         * @brief 리플렉션 desc 를 디스크 파일에서 읽습니다. 에셋 id 로 풀지 않고 마운트된 팩도 보지 않습니다.
         * @param diskPath 디스크 경로(쿠커가 소스 트리를 훑어 얻은 경로 · 테스트의 임시 파일).
         * @details 소스 트리를 디스크로 훑은 쿠커 · 도구 · 테스트용 입구입니다. 같은 경로를 `loadDesc` 에 넣으면 콘텐츠 루트 안 절대 경로라
         *          팩 전용 구성(Shipping)의 낱개 파일 거절에 걸립니다 — 디스크를 읽는다는 뜻을 이름으로 드러내 런타임 읽기와 가릅니다.
         *          게임 런타임 코드는 쓰지 않습니다.
         */
        template <typename DescType>
        [[nodiscard]] static bool loadDescFromDiskFile( const DiskPath& diskPath, DescType& outDesc, const ReflectedXMLReadParams& params = {} )
        {
            static_assert( internal::kIsDataAsset<DescType> == false, "a data asset (kAssetType, validate or postLoad) reads through loadAssetFromDiskFile or ReflectedXMLAsset" );
            return readStaged( outDesc, params, [&diskPath]( DescType& staged, const ReflectedXMLReadParams& stagedParams )
            { return loadDescFromDiskFileInternal( diskPath, &staged, DescType::StaticType(), stagedParams ); } );
        }

        /** @brief 리플렉션 desc 를 XML 글에서 읽습니다(에디터가 저장하지 않은 편집을 미리 본다). 규칙 · 부모 펼치기는 파일 읽기와 같고 @p sourceName 은 로그에 찍는 이름입니다. */
        template <typename DescType>
        [[nodiscard]] static bool loadDescFromDetachedText( string_view text, string_view sourceName, DescType& outDesc, const ReflectedXMLReadParams& params = {} )
        {
            static_assert( internal::kIsDataAsset<DescType> == false, "a data asset (kAssetType, validate or postLoad) reads through loadAssetFromDetachedText or ReflectedXMLAsset" );
            return readStaged( outDesc, params, [text, sourceName]( DescType& staged, const ReflectedXMLReadParams& stagedParams )
            { return parseDesc( sourceName, AssetID{}, string( text ), &staged, DescType::StaticType(), stagedParams ); } );
        }

        /**
         * @brief 데이터 에셋 하나를 에셋 id 로 읽습니다. 새 에셋에 합쳐 엄격하게 읽고, 검사하고, 읽은 뒤 단계까지 통과해야 @p outAsset 으로 옮깁니다.
         * @details 실패하면 @p outAsset 은 부르기 전 값 그대로다. 언리얼 재가져오기 · 유니티 `AssetDatabase` 가 실패한 다시 읽기에 앞 에셋을 지키는 것과 같다(핫 리로드가 지면 쓰던 값을 잃지 않는다).
         *          종류는 칸과 검사 `void validate( ValidationContext& context ) const`(오류는 문맥에 적고 로더가 로그로 낸다)만 적는다.
         *          언리얼 `UDataAsset` · 유니티 `ScriptableObject` · Godot `Resource` 처럼 읽는 몸통을 종류마다 다시 쓰지 않는다. 복사한 몸통은 id 를 버리는 입구와 갈라진 로그를 낳았다.
         *          종류가 더 받는 것(원문의 `_base` · 같은 글 안의 부모 펼치기)은 @p params 로 넘긴다. `_pOutBaseID` 는 @p outAsset 의 칸을 가리켜도 된다(옮긴 뒤에 채운다).
         */
        template <typename TAsset>
        [[nodiscard]] static bool loadAsset( const AssetID& assetID, TAsset& outAsset, const ReflectedXMLReadParams& params = {} )
        {
            return readStaged( outAsset, params, [&assetID]( TAsset& staged, const ReflectedXMLReadParams& stagedParams )
            { return finishAsset( loadDescInternal( assetID, &staged, TAsset::StaticType(), stagedParams ), assetID.view(), staged ); } );
        }

        /** @brief `loadAsset` 의 글 판입니다. 에셋 id 가 없어 덮어쓰기 층 · 다시 읽기 기록을 받지 않는다(테스트 · 에디터 미리 보기). @p sourceName 은 로그에 찍는 이름입니다. */
        template <typename TAsset>
        [[nodiscard]] static bool loadAssetFromDetachedText( string_view text, string_view sourceName, TAsset& outAsset, const ReflectedXMLReadParams& params = {} )
        {
            return readStaged( outAsset, params, [text, sourceName]( TAsset& staged, const ReflectedXMLReadParams& stagedParams )
            { return finishAsset( parseDesc( sourceName, AssetID{}, string( text ), &staged, TAsset::StaticType(), stagedParams ), sourceName, staged ); } );
        }

        /**
         * @brief 에디터가 떠 둔 되돌리기 스냅샷 글을 읽습니다. 검사(`validate` · 필수 칸 · 값의 범위)는 거절하지 않고 읽은 뒤 단계(`postLoad`)만 돌린다. 모르는 칸 · 읽지 못한 값은 실패다.
         * @details 스냅샷은 편집 중 상태라 저장 검사를 아직 통과하지 못할 수 있다(입력을 잇기 전의 노드). 검사에 지면 되돌리기가 문서를 잃는다.
         *          언리얼 트랜잭션도 되돌리기에서 에셋 검사를 돌리지 않는다. 저장은 따로 검사한다. 실패하면 @p outAsset 은 부르기 전 값 그대로다.
         */
        template <typename TAsset>
        [[nodiscard]] static bool restoreAssetFromSnapshotText( string_view text, string_view sourceName, TAsset& outAsset, const ReflectedXMLReadParams& params = {} )
        {
            return readStaged( outAsset, params, [text, sourceName]( TAsset& staged, const ReflectedXMLReadParams& stagedParams )
            {
                ReflectedXMLReadParams snapshotParams = stagedParams;
                snapshotParams._bSnapshot             = true;
                const bool bRead                      = parseDesc( sourceName, AssetID{}, string( text ), &staged, TAsset::StaticType(), snapshotParams );
                if constexpr ( internal::HasPostLoad<TAsset>::value )
                    return bRead && staged.postLoad( sourceName );
                return bRead;
            } );
        }

        /** @brief `loadAsset` 의 디스크 파일 판입니다(`loadDescFromDiskFile` 과 같은 자리 — 쿠커 · 도구 · 테스트). */
        template <typename TAsset>
        [[nodiscard]] static bool loadAssetFromDiskFile( const DiskPath& diskPath, TAsset& outAsset, const ReflectedXMLReadParams& params = {} )
        {
            return readStaged( outAsset, params, [&diskPath]( TAsset& staged, const ReflectedXMLReadParams& stagedParams )
            { return finishAsset( loadDescFromDiskFileInternal( diskPath, &staged, TAsset::StaticType(), stagedParams ), diskPath.str(), staged ); } );
        }

        /**
         * @brief 리플렉션 desc 를 XML 로 씁니다. 형식 기본값과 같은 칸은 쓰지 않습니다(필수 칸은 씁니다).
         * @param absPath 쓸 디스크 경로(에셋 id 를 디스크 자리로 푸는 일은 부르는 쪽 - `AssetPaths::toDiskPath`)
         * @return 성공 여부.
         * @note 그래서 코드의 기본값을 바꾸면 그 칸을 적지 않은 파일의 값도 바뀝니다(`docs/agents/DataInheritance.md`).
         */
        template <typename DescType>
        [[nodiscard]] static bool saveDesc( const AbsolutePath& absPath, const DescType& desc )
        {
            return saveDescInternal( absPath, &desc, nullptr, {}, DescType::StaticType() );
        }

        /**
         * @brief 리플렉션 desc 를 @p baseID 의 자식으로 씁니다. 부모와 같은 칸은 쓰지 않고 루트에 `_base` 를 적습니다.
         * @return 부모를 읽지 못하면 쓰지 않고 false 입니다 — 모든 칸을 적어 부모를 끊지 않습니다.
         * @details 부모는 칸을 견주려고 글 그대로 읽는다(검사 · 읽은 뒤 단계를 돌리지 않는다). 읽은 뒤 단계가 채운 값이 차이로 적히면 안 되므로 데이터 에셋도 이 길이다.
         */
        template <typename DescType>
        [[nodiscard]] static bool saveDescAsChild( const AbsolutePath& absPath, const DescType& desc, const AssetID& baseID )
        {
            DescType base{};
            if ( loadDescInternal( baseID, &base, DescType::StaticType(), {} ) == false )
                return false;
            return saveDescInternal( absPath, &desc, &base, baseID.view(), DescType::StaticType() );
        }

        /** @brief 데이터 에셋의 `toXML()` 글을 칸을 빼지 않고 씁니다(`loadAssetFromDiskFile` 의 저장 짝). 빈 경로면 false 입니다. */
        [[nodiscard]] static bool saveCompleteText( const AbsolutePath& absPath, const string& xmlText );

    private:
        /**
         * @brief @p fnRead 로 새 값에 읽고(`StagedRead`), 다 읽었을 때만 @p outTarget 으로 옮깁니다. desc 읽기와 데이터 에셋 읽기가 이 한 길을 지난다.
         * @details 원문의 `_base` 는 옮긴 뒤에 쓴다. `_pOutBaseID` 가 @p outTarget 의 칸을 가리켜도 덮이지 않고, 실패하면 그 칸도 부르기 전 값 그대로다.
         */
        template <typename T, typename TRead>
        [[nodiscard]] static bool readStaged( T& outTarget, const ReflectedXMLReadParams& params, const TRead& fnRead )
        {
            string                 baseID;
            ReflectedXMLReadParams stagedParams = params;
            stagedParams._pOutBaseID            = params._pOutBaseID != nullptr ? &baseID : nullptr;
            if ( StagedRead::into( outTarget, [&]( T& staged )
            { return fnRead( staged, stagedParams ); } ) == false )
                return false;
            if ( params._pOutBaseID != nullptr )
                *params._pOutBaseID = std::move( baseID );
            return true;
        }

        /**
         * @brief 읽었으면 검사하고 읽은 뒤 단계를 돌립니다. 하나라도 틀리면 false 이고, 부르는 쪽(`readStaged`)이 읽던 값을 버린다. 검사는 const 로 부른다(검사가 값을 고치면 읽은 글과 에셋이 갈린다).
         * @details 읽은 값으로 다른 값을 채우는 종류(색인 · 정규화 · 모듈 에셋 펼치기)는 공개 멤버 `bool postLoad( string_view sourceLabel )` 을 둔다.
         *          언리얼 `UObject::PostLoad` 처럼 종류의 멤버라 함수를 지운 칸(`void*`)이 필요 없다. 검사 뒤에 돈다. 틀리면 오류를 남기고 false 다.
         *          둘 다 없는 종류는 컴파일되지 않는다(아무것도 보지 않는 로더를 막는다). private 으로 두면 찾지 못해 건너뛰므로 공개한다.
         */
        template <typename TAsset>
        [[nodiscard]] static bool finishAsset( const bool bRead, const string_view sourceLabel, TAsset& asset )
        {
            constexpr bool bHasValidate = internal::HasValidate<TAsset>::value;
            constexpr bool bHasPostLoad = internal::HasPostLoad<TAsset>::value;
            static_assert( bHasValidate || bHasPostLoad, "a data asset needs `void validate( ValidationContext& ) const` or a public `bool postLoad( string_view )`" );
            bool bOk = bRead;
            if constexpr ( bHasValidate )
                bOk = bOk && ValidationContext::validateAndReport( static_cast<const TAsset&>( asset ), sourceLabel );
            if constexpr ( bHasPostLoad )
                bOk = bOk && asset.postLoad( sourceLabel );
            return bOk;
        }

        /**
         * @brief 템플릿을 얇게 두려고 타입을 지운 실제 구현입니다(`XMLSerializer` 는 .cpp 에서만 봅니다).
         * @details 에셋 id 와 디스크 경로는 입구를 형식으로 가른다 — 한 함수가 열거형으로 고르면 같은 `string_view` 가 어느 쪽으로도 흘러간다.
         */
        [[nodiscard]] static bool loadDescInternal( const AssetID& assetID, void* pDesc, const TypeInfo* pTypeInfo, const ReflectedXMLReadParams& params );
        /** @brief 디스크 파일 판입니다. */
        [[nodiscard]] static bool loadDescFromDiskFileInternal( const DiskPath& diskPath, void* pDesc, const TypeInfo* pTypeInfo, const ReflectedXMLReadParams& params );
        /**
         * @brief 두 입구가 읽은 본문을 desc 로 풉니다. @p sourceName 은 로그에 찍는 이름입니다.
         * @param assetID 에셋 입구면 그 id(덮어쓰기 층 · 다시 읽기 기록), 디스크 입구면 빈 id 입니다.
         */
        [[nodiscard]] static bool parseDesc( string_view sourceName, const AssetID& assetID, const string& text, void* pDesc, const TypeInfo* pTypeInfo, const ReflectedXMLReadParams& params );
        /** @brief 쓰기 쪽의 같은 구현입니다. @p pParent 는 @p baseID 의 부모이고 같은 칸은 쓰지 않습니다. nullptr 이면 부모가 없어 형식 기본값과 견줍니다. */
        [[nodiscard]] static bool saveDescInternal( const AbsolutePath& absPath, const void* pDesc, const void* pParent, string_view baseID, const TypeInfo* pTypeInfo );
    };

    /**
     * @class ReflectedXMLAsset
     * @brief 데이터 에셋이 물려받으면 `loadFromAsset( id )` 와 `loadFromDetachedText( xmlText, sourceName )` 가 생깁니다. 둘 다 `ReflectedXMLFile::loadAsset` 한 길로 읽는다.
     * @details 종류는 칸과 `validate` · `postLoad`(읽은 뒤 단계 — `ReflectedXMLFile::finishAsset`)만 적는다(언리얼 `UDataAsset`, GameFramework 카탈로그의 `XMLCatalog` 와 같은 자리).
     *          종류의 로더(`AssetTypeLoader::of`)와 테스트 · 에디터 미리 보기가 이 이름을 부른다. 공유 캐시로만 읽게 할 종류는 `private: using ReflectedXMLAsset<T>::loadFromAsset;` 으로 가린다.
     *          읽기 옵션(`_base` · 펼치기)이 필요한 종류는 물려받지 않고 자기 함수를 둔다.
     */
    template <typename TAsset>
    class ReflectedXMLAsset // NOLINT(bugprone-crtp-constructor-accessibility): 파생이 공개 칸만 둔 집합체다 — 생성자를 private 으로 두면 C++20 구성(`SW_ENABLE_STL_SOURCE_LOCATION`)에서 `T{}` 가 바탕 생성자에 닿지 못한다
    {
    public:
        /** @brief 에셋 id 로 읽습니다. 실패하면 오류를 남기고 에셋은 부르기 전 값 그대로입니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID ) { return ReflectedXMLFile::loadAsset( assetID, static_cast<TAsset&>( *this ) ); }
        /** @brief XML 글에서 읽습니다(테스트 · 에디터 미리 보기). @p sourceName 은 로그에 찍는 이름입니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName = "<text>" )
        {
            return ReflectedXMLFile::loadAssetFromDetachedText( xmlText, sourceName, static_cast<TAsset&>( *this ) );
        }
        /** @brief 되돌리기 스냅샷 글에서 읽습니다(`ReflectedXMLFile::restoreAssetFromSnapshotText` — 검사 없음). 실패하면 값은 그대로다. */
        [[nodiscard]] bool restoreFromSnapshotText( string_view xmlText, string_view sourceName )
        {
            return ReflectedXMLFile::restoreAssetFromSnapshotText( xmlText, sourceName, static_cast<TAsset&>( *this ) );
        }

    private:
        /** @brief 디스크 파일에서 읽습니다(쿠커 · 도구 · 테스트 — `ReflectedXMLFile::loadDescFromDiskFile` 과 같은 자리). */
        [[nodiscard]] bool loadFromFile( const DiskPath& diskPath ) { return ReflectedXMLFile::loadAssetFromDiskFile( diskPath, static_cast<TAsset&>( *this ) ); }
    };
} // namespace sw
