#include "spatialstore.h"
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QTemporaryDir>
#include <QRegularExpression>
#include <map>
#include <stdexcept>
#ifdef OSM_WB_HAVE_SQLITE
#include <sqlite3.h>
#endif
#ifdef OSM_WB_HAVE_PQ_EXPORT
#include <libpq-fe.h>
#endif

namespace osm::io {
namespace {
[[noreturn]] void failure(const QString &s) { throw std::runtime_error(s.toUtf8().constData()); }
const QStringList geometryTables{"points","lines","areas"};
const QStringList geometryTypes{"POINT","LINESTRING","MULTIPOLYGON"};
const QStringList tables{"sources","objects","object_tags","way_nodes","relation_members","export_issues","points","lines","areas"};
const QStringList definitions{
    "source_id INTEGER PRIMARY KEY, source_name TEXT NOT NULL, source_crs TEXT NOT NULL",
    "object_key BIGINT PRIMARY KEY, source_id INTEGER NOT NULL REFERENCES sources, osm_type TEXT NOT NULL, osm_id BIGINT NOT NULL, timestamp_ms BIGINT, UNIQUE(source_id,osm_type,osm_id)",
    "object_key BIGINT NOT NULL REFERENCES objects, tag_key TEXT NOT NULL, tag_value TEXT NOT NULL, PRIMARY KEY(object_key,tag_key)",
    "way_key BIGINT NOT NULL REFERENCES objects, seq INTEGER NOT NULL, node_id BIGINT NOT NULL, PRIMARY KEY(way_key,seq)",
    "relation_key BIGINT NOT NULL REFERENCES objects, seq INTEGER NOT NULL, member_type TEXT NOT NULL, member_id BIGINT NOT NULL, role TEXT NOT NULL, PRIMARY KEY(relation_key,seq)",
    "source_id INTEGER NOT NULL REFERENCES sources, osm_type TEXT NOT NULL, osm_id BIGINT NOT NULL, reason TEXT NOT NULL"
};
const QString featureFields="source_id INTEGER NOT NULL REFERENCES sources, osm_type TEXT NOT NULL, osm_id BIGINT NOT NULL, name TEXT, highway TEXT, building TEXT, osm_tags TEXT NOT NULL";
const QStringList indexSql{
    "CREATE INDEX way_nodes_ref ON way_nodes(node_id)",
    "CREATE INDEX relation_members_ref ON relation_members(member_type,member_id)",
    "CREATE VIEW resolved_way_nodes AS SELECT n.*, o.source_id, child.object_key AS node_key FROM way_nodes n JOIN objects o ON o.object_key=n.way_key LEFT JOIN objects child ON child.source_id=o.source_id AND child.osm_type='node' AND child.osm_id=n.node_id",
    "CREATE VIEW resolved_members AS SELECT m.*, o.source_id, child.object_key AS member_key FROM relation_members m JOIN objects o ON o.object_key=m.relation_key LEFT JOIN objects child ON child.source_id=o.source_id AND child.osm_type=m.member_type AND child.osm_id=m.member_id"
};
void checkCancel(std::atomic_bool *cancel) {if(cancel && cancel->load()) failure("导出已取消");}
#ifdef OSM_WB_HAVE_SQLITE
class SqliteStore final : public SpatialStore {
    QString path;
    QString srid;
    QTemporaryFile tmp;
    sqlite3 *db=nullptr;
    QHash<QString,sqlite3_stmt*> inserts;
    std::atomic_bool *cancel;
    void exec(const QString &sql) {
        char *msg=nullptr;
        if(sqlite3_exec(db,sql.toUtf8().constData(),nullptr,nullptr,&msg)!=SQLITE_OK) {
            QString reason=QString::fromUtf8(msg); sqlite3_free(msg); failure(reason);
        }
    }
    void close() {
        for(auto stmt:inserts) sqlite3_finalize(stmt);
        inserts.clear();
        if(db) sqlite3_close(db);
        db=nullptr;
    }
public:
    SqliteStore(const QString &target,int code,std::atomic_bool *flag)
        :path(target),srid(QString::number(code)),tmp(QFileInfo(target).absolutePath()+"/.osm-export-XXXXXX"),cancel(flag) {}
    void init() {
        if(!tmp.open()) failure(tmp.errorString());
        tmp.close();
        if(sqlite3_open_v2(tmp.fileName().toUtf8().constData(),&db,SQLITE_OPEN_READWRITE,nullptr)!=SQLITE_OK) failure("无法创建 SQLite 临时库");
        QString mod=qEnvironmentVariable("OSM_SPATIALITE_ROOT","mod_spatialite");
        if(QFileInfo(mod).isDir()) mod=QDir(mod).filePath("mod_spatialite");
        char *msg=nullptr;
        sqlite3_enable_load_extension(db,1);
        int rc=sqlite3_load_extension(db,mod.toUtf8().constData(),"sqlite3_modspatialite_init",&msg);
        sqlite3_enable_load_extension(db,0);
        if(rc!=SQLITE_OK) {QString why=QString::fromUtf8(msg);sqlite3_free(msg);failure("无法加载 SpatiaLite："+why);}
        exec("PRAGMA foreign_keys=ON");
        exec("SELECT InitSpatialMetadata(1)");
        exec("BEGIN");
        for(int i=0;i<definitions.size();++i) exec("CREATE TABLE "+tables[i]+"("+definitions[i]+")");
        for(int i=0;i<3;++i) {
            const auto t=geometryTables[i];
            exec("CREATE TABLE "+t+"(fid INTEGER PRIMARY KEY REFERENCES objects(object_key),"+featureFields+")");
            exec("SELECT AddGeometryColumn('"+t+"','geom',"+srid+",'"+geometryTypes[i]+"','XY',1)");
        }
        if (cancel) sqlite3_progress_handler(db,10000,[](void *ptr){return static_cast<std::atomic_bool*>(ptr)->load()?1:0;},cancel);
    }
    ~SqliteStore() override {close();}
    void row(const QString &table,const QVariantList &values) override {
        auto stmt=inserts.value(table,nullptr);
        if(!stmt) {
            QStringList args;
            for(int i=0;i<values.size();++i) args.append("?");
            if(geometryTables.contains(table)) args.last()="GeomFromText(?,"+srid+")";
            auto sql=("INSERT INTO "+table+" VALUES("+args.join(',')+")").toUtf8();
            if(sqlite3_prepare_v2(db,sql.constData(),-1,&stmt,nullptr)!=SQLITE_OK) failure(QString::fromUtf8(sqlite3_errmsg(db)));
            inserts.insert(table,stmt);
        }
        for(int i=0;i<values.size();++i) {
            const auto &v=values[i];int rc;
            if(!v.isValid()) rc=sqlite3_bind_null(stmt,i+1);
            else if(v.typeId()==QMetaType::QString) {
                auto utf=v.toString().toUtf8();
                rc=sqlite3_bind_text(stmt,i+1,utf.constData(),utf.size(),SQLITE_TRANSIENT);
            } else rc=sqlite3_bind_int64(stmt,i+1,v.toLongLong());
            if(rc!=SQLITE_OK) failure(QString::fromUtf8(sqlite3_errmsg(db)));
        }
        if(sqlite3_step(stmt)!=SQLITE_DONE) failure(table+": "+QString::fromUtf8(sqlite3_errmsg(db)));
        sqlite3_reset(stmt);
    }
    void finish() override {
        for (const auto &table : geometryTables) {
            const auto sql = ("SELECT CreateSpatialIndex('" + table + "','geom')").toUtf8();
            sqlite3_stmt *statement = nullptr;
            const bool prepared = sqlite3_prepare_v2(db, sql.constData(), -1, &statement, nullptr) == SQLITE_OK;
            const bool indexed = prepared && sqlite3_step(statement) == SQLITE_ROW && sqlite3_column_int(statement,0) == 1;
            sqlite3_finalize(statement);
            if (!indexed) failure("空间索引创建失败：" + table);
        }
        for(const auto &sql:indexSql) exec(sql);
        exec("COMMIT");
        char *msg=nullptr;
        auto check=[](void*,int,char **cols,char**) -> int {return !cols[0] || QByteArray(cols[0])!="ok";};
        if(sqlite3_exec(db,"PRAGMA integrity_check",check,nullptr,&msg)!=SQLITE_OK) {
            sqlite3_free(msg);failure("SQLite 完整性检查失败");
        }
        auto foreignKeyViolation = [](void*,int,char**,char**) -> int { return 1; };
        if (sqlite3_exec(db,"PRAGMA foreign_key_check",foreignKeyViolation,nullptr,nullptr) != SQLITE_OK)
            failure("SQLite 外键检查失败");
        close();checkCancel(cancel);
        QFile in(tmp.fileName());QSaveFile out(path);
        if(!in.open(QIODevice::ReadOnly)||!out.open(QIODevice::WriteOnly)) failure("不能发布 SQLite 文件");
        QByteArray buf(1024*1024,Qt::Uninitialized);
        while(true) {
            checkCancel(cancel);
            auto n=in.read(buf.data(),buf.size());
            if(n<0 || (n && out.write(buf.constData(),n)!=n)) failure("复制 SQLite 数据库失败");
            if(!n) break;
        }
        checkCancel(cancel);
        if(!out.commit()) failure(out.errorString());
    }
};
#endif

#ifdef OSM_WB_HAVE_PQ_EXPORT
class PgStore final : public SpatialStore {
    PGconn *conn=nullptr;
    QString srid;
    QTemporaryDir dir;
    std::map<QString,std::unique_ptr<QFile>> buffers;
    std::atomic_bool *cancel;
    void command(const QByteArray &sql,ExecStatusType expected=PGRES_COMMAND_OK) {
        auto *res=PQexec(conn,sql.constData());
        bool ok=res && PQresultStatus(res)==expected;
        QString message=QString::fromUtf8(PQerrorMessage(conn));
        PQclear(res);
        if(!ok) failure(message);
    }
public:
    explicit PgStore(std::atomic_bool *flag):cancel(flag) {}
    ~PgStore() override {if(conn) PQfinish(conn);}
    void init(const SpatialTarget &t) {
        srid = QString::number(t.srid);
        if(!QRegularExpression("^[A-Za-z_][A-Za-z0-9_]{0,62}$").match(t.schema).hasMatch()) failure("schema 仅支持 1–63 位字母、数字和下划线");
        if(!dir.isValid()) failure("数据库导出暂存目录不可用");
        const auto host=t.host.toUtf8(),port=QByteArray::number(t.port),db=t.database.toUtf8(),user=t.user.toUtf8(),pass=t.password.toUtf8();
        const char *keys[]={"host","port","dbname","user","password","connect_timeout","client_encoding",nullptr};
        const char *vals[]={host.constData(),port.constData(),db.constData(),user.constData(),pass.constData(),"10","UTF8",nullptr};
        conn=PQconnectdbParams(keys,vals,0);
        if(PQstatus(conn)!=CONNECTION_OK) failure(QString::fromUtf8(PQerrorMessage(conn)));
        command("BEGIN");
        auto schema='"'+t.schema.toUtf8()+'"';
        command("CREATE SCHEMA "+schema);
        command("SET LOCAL search_path TO "+schema+",public");
        command("SELECT postgis_version()",PGRES_TUPLES_OK);
        for(int i=0;i<definitions.size();++i) command(("CREATE TABLE "+tables[i]+"("+definitions[i]+")").toUtf8());
        for(int i=0;i<3;++i) command(("CREATE TABLE "+geometryTables[i]+"(fid BIGINT PRIMARY KEY REFERENCES objects(object_key),"+featureFields+",geom geometry("+geometryTypes[i]+","+srid+") NOT NULL)").toUtf8());
        for(const auto &name:tables) {
            auto file=std::make_unique<QFile>(dir.filePath(name));
            if(!file->open(QIODevice::ReadWrite)) failure(file->errorString());
            buffers.emplace(name,std::move(file));
        }
    }
    void row(const QString &table,const QVariantList &values) override {
        QByteArray line;
        for(int i=0;i<values.size();++i) {
            if(i) line+='\t';
            const auto &v=values[i];
            if(!v.isValid()) {line+="\\N";continue;}
            auto value=v.toString().toUtf8();
            value.replace("\\","\\\\").replace("\t","\\t").replace("\r","\\r").replace("\n","\\n");
            if(i==values.size()-1 && geometryTables.contains(table)) line+="SRID="+srid.toUtf8()+";";
            line+=value;
        }
        line+='\n';
        auto &file=*buffers.at(table);
        if(file.write(line)!=line.size()) failure(file.errorString());
    }
    void finish() override {
        for(const auto &name:tables) {
            checkCancel(cancel);
            auto &f=*buffers.at(name);
            if(!f.flush() || !f.seek(0)) failure(f.errorString());
            command("COPY "+name.toUtf8()+" FROM STDIN",PGRES_COPY_IN);
            QByteArray buf(1024*1024,Qt::Uninitialized);
            while(true) {
                checkCancel(cancel);
                auto n=f.read(buf.data(),buf.size());
                if(n<0) failure(f.errorString());
                if(!n) break;
                if(PQputCopyData(conn,buf.constData(),int(n))!=1) failure(QString::fromUtf8(PQerrorMessage(conn)));
            }
            if(PQputCopyEnd(conn,nullptr)!=1) failure(QString::fromUtf8(PQerrorMessage(conn)));
            while(auto *res=PQgetResult(conn)) {
                const bool ok=PQresultStatus(res)==PGRES_COMMAND_OK;
                QString err=QString::fromUtf8(PQresultErrorMessage(res));PQclear(res);
                if(!ok) failure(err);
            }
        }
        for(const auto &t:geometryTables) command(("CREATE INDEX ON "+t+" USING GIST(geom)").toUtf8());
        for(const auto &sql:indexSql) command(sql.toUtf8());
        checkCancel(cancel);command("COMMIT");
    }
};
#endif
}

std::unique_ptr<SpatialStore> openSpatialStore(const SpatialTarget &target,std::atomic_bool *cancel) {
    if(target.kind==SpatialTarget::Spatialite) {
#ifdef OSM_WB_HAVE_SQLITE
        auto store=std::make_unique<SqliteStore>(target.path,target.srid,cancel);store->init();return store;
#else
        failure("当前构建缺少 SQLite 开发库");
#endif
    }
#ifdef OSM_WB_HAVE_PQ_EXPORT
    auto store=std::make_unique<PgStore>(cancel);store->init(target);return store;
#else
    failure("当前构建缺少 PostgreSQL libpq");
#endif
}
}
