#pragma once
#include <QString>
#include <QList>
#include <QRegularExpression>

struct GlossaryEntry {
    QString term;
    QString replacement;
    QRegularExpression regex; // pre-compiled in Glossary::load() for applyToText()
};

class Glossary {
public:
    static QString filePath();
    static QList<GlossaryEntry> load();
    static bool save(const QList<GlossaryEntry> &entries);

    static QString applyToText(const QList<GlossaryEntry> &entries, const QString &text);
    // 自然句詞彙提示（稀有詞置尾，供支援 prompt 的模型使用）
    static QString hotwordPromptNatural(const QList<GlossaryEntry> &entries, int maxTerms = 50);
    static QStringList preferredTerms(const QList<GlossaryEntry> &entries, int maxTerms = 50);
    // 輕量 H-PRM：大詞庫時按長度/中文優先做 top-N 截斷，保留可擴充為拼音相似度檢索
    static QList<GlossaryEntry> selectTopEntries(const QList<GlossaryEntry> &entries, int maxTerms);
};
