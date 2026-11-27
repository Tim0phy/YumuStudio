#include "uilanguage.h"

#include "appconfig.h"

#include <QApplication>
#include <QTranslator>

namespace {
QTranslator *g_translator = nullptr;

// The generated catalog stores every source string in one Runtime context so
// the exact-source translation remains usable across widgets and dialogs.
class RuntimeTranslator final : public QTranslator {
public:
    explicit RuntimeTranslator(QObject *parent = nullptr) : QTranslator(parent) {}

    QString translate(const char *context, const char *sourceText,
                      const char *disambiguation, int n) const override
    {
        const QString runtime = QTranslator::translate("Runtime", sourceText, disambiguation, n);
        return runtime.isEmpty()
            ? QTranslator::translate(context, sourceText, disambiguation, n)
            : runtime;
    }
};
}

namespace UiLanguage {
void installTranslator(QApplication *application)
{
    if (!application) return;
    if (g_translator) {
        application->removeTranslator(g_translator);
        delete g_translator;
        g_translator = nullptr;
    }
    const QString language = AppConfig::instance().system.language == QLatin1String("en")
        ? QStringLiteral("en") : QStringLiteral("zh_TW");
    auto *translator = new RuntimeTranslator(application);
    if (translator->load(QStringLiteral(":/i18n/yumu_%1.qm").arg(language))) {
        g_translator = translator;
        application->installTranslator(g_translator);
    } else {
        delete translator;
    }
}
} // namespace UiLanguage
