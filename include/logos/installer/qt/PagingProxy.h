// logos/installer/qt/PagingProxy.h — Host-shell QAbstractProxyModel paging proxy
// for Logos Basecamp Welcome/Onboarding and shell lists.
#pragma once

#include <QAbstractProxyModel>
#include <QList>

namespace logos::installer::qt {

class PagingProxy : public QAbstractProxyModel {
    Q_OBJECT
    Q_PROPERTY(int pageSize READ pageSize WRITE setPageSize NOTIFY totalCountChanged)
    Q_PROPERTY(int currentPage READ currentPage WRITE setCurrentPage NOTIFY currentPageChanged)
    Q_PROPERTY(int pageCount READ pageCount NOTIFY totalCountChanged)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY totalCountChanged)

public:
    explicit PagingProxy(QObject* parent = nullptr);

    void setSourceModel(QAbstractItemModel* sourceModel) override;

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QModelIndex index(int row, int column, const QModelIndex& parent = {}) const override;
    QModelIndex parent(const QModelIndex& child) const override;
    QModelIndex mapToSource(const QModelIndex& proxyIndex) const override;
    QModelIndex mapFromSource(const QModelIndex& sourceIndex) const override;
    QHash<int, QByteArray> roleNames() const override;

    int pageSize() const { return m_pageSize; }
    void setPageSize(int size);
    int currentPage() const { return m_currentPage; }
    void setCurrentPage(int page);
    int pageCount() const;
    int totalCount() const;

signals:
    void totalCountChanged();
    void currentPageChanged(int page);

private:
    void onSourceReset();
    void onSourceDataChanged(const QModelIndex& topLeft, const QModelIndex& bottomRight,
                             const QList<int>& roles);
    int pageOffset() const { return (m_currentPage - 1) * m_pageSize; }

    int m_pageSize = 20;
    int m_currentPage = 1;
    QList<QMetaObject::Connection> m_sourceConnections;
};

}  // namespace logos::installer::qt
