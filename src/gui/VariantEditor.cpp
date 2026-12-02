#include "rpe/gui/VariantEditor.h"

#include "rpe/core/TypeRelease.h"
#include "rpe/core/TypeRenderer.h"
#include "rpe/gui/PropertyEditor.h"

#include <QLabel>
#include <QVBoxLayout>

namespace rpe
{

    VariantEditor::VariantEditor(QWidget* parent)
        : QWidget(parent)
    {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(2);

        _typeLabel = new QLabel(tr("<no value>"), this);
        _typeLabel->setStyleSheet(QStringLiteral("font-weight: bold; padding: 2px 4px;"));
        layout->addWidget(_typeLabel);

        _editor = new PropertyEditor(this);
        _editor->setEditPolicy(EditPolicy::WriteBack);
        _editor->setInstanceProvider([this] { return _wrapper.instance(); });
        layout->addWidget(_editor, 1);
        // A plugin unloading: an owned value of its type is its code — drop it now
        // (any thread, plain data only); the tree unbinds itself.
        _releaseHandle = addTypeReleaseHandler([this](const std::vector<rttr::type>& released) {
            if (_wrapper.isValid() && isReleased(_wrapper.type(), released))
            {
                _wrapper = RttrVariantWrapper();
            }
        });

        connect(_editor, &PropertyEditor::propertyEdited, this, [this](const QString& path, const rttr::variant& v) {
            // The write already landed in _wrapper. Refresh dependent rows
            // (parent struct summaries, array siblings) on the next event-loop
            // turn: doing it synchronously would re-enter the model while
            // setData is still on the stack, and an array-size change would
            // then nest beginInsertRows inside the active edit.
            QMetaObject::invokeMethod(this, [this] { refreshFromSource(); }, Qt::QueuedConnection);
            emit valueChanged(path, v);
        });
    }

    VariantEditor::~VariantEditor()
    {
        removeTypeReleaseHandler(_releaseHandle);
        TypeUseScope scope;
        _wrapper = RttrVariantWrapper();
    }

    void VariantEditor::setVariant(const rttr::variant& v)
    {
        TypeUseScope scope; // _wrapper is what a type release drops (see the handler)
        _wrapper = RttrVariantWrapper(v);
        _rebind();
    }

    void VariantEditor::updateVariant(const rttr::variant& v)
    {
        TypeUseScope scope; // _wrapper is what a type release drops (see the handler)
        // Values-only path: replace the owned copy and re-read through the existing
        // schema. Locally-edited rows (including the one behind an open inline
        // editor, which is pinned while editing) are skipped by refresh(), so live
        // updates never stomp the user's typing.
        if (!_wrapper.isValid() || _wrapper.isLinked() || !v.is_valid()
            || TypeRenderer::rawType(v.get_type()) != _wrapper.type())
        {
            setVariant(v); // type changed / nothing bound → full rebuild
            return;
        }
        _wrapper.value() = v;
        _editor->refresh(_wrapper.instance());
    }

    void VariantEditor::setLinked(rttr::type type, void* obj)
    {
        TypeUseScope scope; // _wrapper is what a type release drops (see the handler)
        _wrapper = RttrVariantWrapper::makeLinked(type, obj);
        _rebind();
    }

    void VariantEditor::clear()
    {
        TypeUseScope scope; // _wrapper is what a type release drops (see the handler)
        _wrapper.clear();
        _editor->unbind();
        _typeLabel->setText(tr("<no value>"));
    }

    void VariantEditor::_rebind()
    {
        TypeUseScope scope; // _wrapper is what a type release drops (see the handler)
        if (!_wrapper.isValid())
        {
            clear();
            return;
        }
        _typeLabel->setText(_wrapper.typeName());
        _editor->bindType(_wrapper.type());
        _editor->refresh(_wrapper.instance());
        _editor->expandAll();
    }

    void VariantEditor::refreshFromSource()
    {
        TypeUseScope scope; // _wrapper is what a type release drops (see the handler)
        if (_wrapper.isValid())
        {
            _editor->refresh(_wrapper.instance());
        }
    }

    bool VariantEditor::isReadOnly() const
    {
        return _editor->isReadOnly();
    }
    void VariantEditor::setReadOnly(bool ro)
    {
        _editor->setReadOnly(ro);
    }

    void VariantEditor::setTypeLabelVisible(bool visible)
    {
        _typeLabel->setVisible(visible);
    }
    bool VariantEditor::isTypeLabelVisible() const
    {
        // isHidden, not isVisible: the answer shouldn't depend on whether the
        // editor itself is on screen yet.
        return !_typeLabel->isHidden();
    }

} // namespace rpe
