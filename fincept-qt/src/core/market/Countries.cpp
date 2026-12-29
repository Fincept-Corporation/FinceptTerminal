#include "core/market/Countries.h"

#include "core/market/MarketProfile.h"

#include <QHash>
#include <QLocale>

namespace fincept::core::market {

namespace {
// ISO 3166-1 alpha-2 and alpha-3 of every country, joined ("ID" + "IDN"); XK is Kosovo's user code.
const char* const kCtryCodes =
    "ADAND AEARE AFAFG AGATG AIAIA ALALB AMARM AOAGO AQATA ARARG ASASM ATAUT AUAUS AWABW AXALA AZAZE "
    "BABIH BBBRB BDBGD BEBEL BFBFA BGBGR BHBHR BIBDI BJBEN BLBLM BMBMU BNBRN BOBOL BQBES BRBRA BSBHS "
    "BTBTN BVBVT BWBWA BYBLR BZBLZ CACAN CCCCK CDCOD CFCAF CGCOG CHCHE CICIV CKCOK CLCHL CMCMR CNCHN "
    "COCOL CRCRI CUCUB CVCPV CWCUW CXCXR CYCYP CZCZE DEDEU DJDJI DKDNK DMDMA DODOM DZDZA ECECU EEEST "
    "EGEGY EHESH ERERI ESESP ETETH FIFIN FJFJI FKFLK FMFSM FOFRO FRFRA GAGAB GBGBR GDGRD GEGEO GFGUF "
    "GGGGY GHGHA GIGIB GLGRL GMGMB GNGIN GPGLP GQGNQ GRGRC GSSGS GTGTM GUGUM GWGNB GYGUY HKHKG HMHMD "
    "HNHND HRHRV HTHTI HUHUN IDIDN IEIRL ILISR IMIMN ININD IOIOT IQIRQ IRIRN ISISL ITITA JEJEY JMJAM "
    "JOJOR JPJPN KEKEN KGKGZ KHKHM KIKIR KMCOM KNKNA KPPRK KRKOR KWKWT KYCYM KZKAZ LALAO LBLBN LCLCA "
    "LILIE LKLKA LRLBR LSLSO LTLTU LULUX LVLVA LYLBY MAMAR MCMCO MDMDA MEMNE MFMAF MGMDG MHMHL MKMKD "
    "MLMLI MMMMR MNMNG MOMAC MPMNP MQMTQ MRMRT MSMSR MTMLT MUMUS MVMDV MWMWI MXMEX MYMYS MZMOZ NANAM "
    "NCNCL NENER NFNFK NGNGA NINIC NLNLD NONOR NPNPL NRNRU NUNIU NZNZL OMOMN PAPAN PEPER PFPYF PGPNG "
    "PHPHL PKPAK PLPOL PMSPM PNPCN PRPRI PSPSE PTPRT PWPLW PYPRY QAQAT REREU ROROU RSSRB RURUS RWRWA "
    "SASAU SBSLB SCSYC SDSDN SESWE SGSGP SHSHN SISVN SJSJM SKSVK SLSLE SMSMR SNSEN SOSOM SRSUR SSSSD "
    "STSTP SVSLV SXSXM SYSYR SZSWZ TCTCA TDTCD TFATF TGTGO THTHA TJTJK TKTKL TLTLS TMTKM TNTUN TOTON "
    "TRTUR TTTTO TVTUV TWTWN TZTZA UAUKR UGUGA UMUMI USUSA UYURY UZUZB VAVAT VCVCT VEVEN VGVGB VIVIR "
    "VNVNM VUVUT WFWLF WSWSM XKXKX YEYEM YTMYT ZAZAF ZMZMB ZWZWE ";
} // namespace

QString iso3_of_country(const QString& iso2) {
    static const QHash<QString, QString> map = [] {
        QHash<QString, QString> m;
        for (const QString& c : QString::fromLatin1(kCtryCodes).split(QLatin1Char(' '), Qt::SkipEmptyParts))
            m.insert(c.left(2), c.mid(2));
        return m;
    }();
    return map.value(iso2.trimmed().toUpper());
}

QString english_country_name(const QString& iso2) {
    const QString code = iso2.trimmed().toUpper();
    // Where Qt's name is not the one data sources use.
    static const QHash<QString, QString> usual = {
        {QStringLiteral("TR"), QStringLiteral("Turkey")},        {QStringLiteral("HK"), QStringLiteral("Hong Kong")},
        {QStringLiteral("MO"), QStringLiteral("Macao")},         {QStringLiteral("KR"), QStringLiteral("South Korea")},
        {QStringLiteral("CI"), QStringLiteral("Cote d'Ivoire")}, {QStringLiteral("MM"), QStringLiteral("Myanmar")},
    };
    if (const auto it = usual.constFind(code); it != usual.constEnd())
        return *it;
    if (iso3_of_country(code).isEmpty())
        return {};
    return QLocale::territoryToString(QLocale::codeToTerritory(code));
}

QString uncovered_option_market() {
    auto& store = MarketProfileStore::instance();
    const MarketProfile& home = store.current();
    if (!home.option_underlyings.isEmpty())
        return {};
    return home.id == QLatin1String("GLOBAL") ? english_country_name(store.home_country()) : market_profile_name(home);
}

QString data_country() {
    auto& store = MarketProfileStore::instance();
    const QString home = store.home_country();
    if (!iso3_of_country(home).isEmpty())
        return home;
    return store.current_id() == QLatin1String("EU") ? QStringLiteral("DE") : QStringLiteral("US");
}

QString data_country_iso3() {
    return iso3_of_country(data_country());
}

QString data_country_name() {
    return english_country_name(data_country());
}

} // namespace fincept::core::market
