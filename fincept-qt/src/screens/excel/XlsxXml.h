// src/screens/excel/XlsxXml.h
// A forward scanner over the UTF-8 XML of a workbook part that reports where each
// tag sits, so a part can be changed by replacing exactly the bytes that change.
// Names are compared without their namespace prefix ("x:row" is "row").
// QtCore only.
#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QString>

namespace fincept::screens::xlsx {

struct XmlTag {
    qsizetype begin = 0; ///< offset of '<'
    qsizetype end = 0;   ///< one past '>'
    qsizetype name = 0;  ///< offset of the qualified name
    qsizetype local = 0; ///< offset of the name without its prefix
    qsizetype name_end = 0;
    bool closing = false; ///< </x>
    bool empty = false;   ///< <x/>
};

class XmlScan {
  public:
    explicit XmlScan(const QByteArray& xml, qsizetype from = 0) : xml_(xml), pos_(from) {}

    /// Next element tag; comments, processing instructions and CDATA are passed
    /// over. False at the end of the data and on malformed input (see failed()).
    bool next(XmlTag* tag);
    /// Skip to just after the element opened by `open`; returns the closing tag's
    /// offset (or the end of an empty element), -1 when it is never closed.
    qsizetype skip(const XmlTag& open);
    bool failed() const { return failed_; }
    qsizetype position() const { return pos_; }
    const QByteArray& xml() const { return xml_; }

    bool is(const XmlTag& tag, const char* local_name) const;
    /// Raw attribute value (entities not decoded), a view into xml(); null when
    /// absent. Matched on the name without prefix, the first one wins.
    QByteArrayView attr(const XmlTag& tag, const char* local_name) const;
    /// Decoded attribute value.
    QString attr_text(const XmlTag& tag, const char* local_name) const;
    /// "x:" of a tag, empty without a prefix.
    QByteArray prefix(const XmlTag& tag) const;

  private:
    bool fail() {
        failed_ = true;
        pos_ = xml_.size();
        return false;
    }
    qsizetype after(const char* terminator, qsizetype from) const;

    const QByteArray xml_; // shared copy: keeps the bytes alive
    qsizetype pos_ = 0;
    bool failed_ = false;
};

/// Character data between two offsets: entities decoded, CDATA unwrapped, tags
/// and comments skipped.
QString xml_text(const QByteArray& xml, qsizetype from, qsizetype to);

/// Text for element content or an attribute value.
QByteArray xml_escape(const QString& text);

/// Office's own escape for characters XML cannot hold: "_x000D_".
QString decode_office_escapes(const QString& text);
QString encode_office_escapes(const QString& text);

/// A start tag's bytes with one attribute set (replaced or appended) or removed.
QByteArray with_attr(const QByteArray& tag_bytes, const char* name, const QByteArray& value);
QByteArray without_attr(const QByteArray& tag_bytes, const char* name);

/// True when a strict parser reads the whole document.
bool xml_well_formed(const QByteArray& xml);

/// Part text as UTF-8 (UTF-16 parts are converted, a byte-order mark is
/// dropped). Null when the declared encoding cannot be read here.
QByteArray xml_as_utf8(const QByteArray& part, bool* was_utf8 = nullptr);

} // namespace fincept::screens::xlsx
