/*
 * This file is part of QMicroz,
 * under the MIT License.
 * https://github.com/artemvlas/qmicroz
 *
 * Copyright (c) 2024 - present Artem Vlasenko
 * artemvlas (at) proton (dot) me
*/

#define WARNING_ZIPNOTSET "QMicroz: Zip archive is not set."
#define WARNING_WRONGMODE "QMicroz: Wrong archive mode."
#define WARNING_WRONGPATH "QMicroz: Wrong path:"
#define WARNING_NOINPUTDATA "QMicroz: No input data."

#define CH_SPACE ' '
#define RESULT_OK "OK"
#define RESULT_EXISTS "EXISTS"
#define RESULT_FAILED "FAILED"

#define PZIP static_cast<mz_zip_archive *>(m_archive)

// Returns "no compression" for micro files (< 41 bytes), for others by default
#define COMPLEVEL(x) ((x) > 40 ? MZ_DEFAULT_COMPRESSION : MZ_NO_COMPRESSION)

#include "qmicroz.h"
#include "miniz.h"
#include <QDir>
#include <QDirIterator>
#include <QStringBuilder>
#include <QDebug>
#include <iostream>

const QString QMicroz::s_zip_ext = QStringLiteral(u".zip");

QMicroz::QMicroz(QObject *parent)
    : QObject(parent) {}

QMicroz::QMicroz(const char* zipPath, QObject *parent)
    : QObject(parent)
{
    setZipFile(QString(zipPath));
}

QMicroz::QMicroz(const QString &zipPath, QObject *parent)
    : QObject(parent)
{
    setZipFile(zipPath);
}

QMicroz::QMicroz(const QString &zipPath, Mode mode, QObject *parent)
    : QObject(parent)
{
    setZipFile(zipPath, mode);
}

QMicroz::QMicroz(const QByteArray &bufferedZip, QObject *parent)
    : QObject(parent)
{
    setZipBuffer(bufferedZip);
}

QMicroz::~QMicroz()
{
    closeArchive();
}

bool QMicroz::isModeReading() const
{
    return m_archive && (PZIP->m_zip_mode == mz_zip_mode::MZ_ZIP_MODE_READING);
}

bool QMicroz::isModeWriting() const
{
    return m_archive && (PZIP->m_zip_mode == mz_zip_mode::MZ_ZIP_MODE_WRITING);
}

void QMicroz::setVerbose(bool enable)
{
    m_verbose = enable;
}

bool QMicroz::setZipFile(const QString &zipPath, Mode mode)
{
    // close the currently opened one if any
    closeArchive();

    Mode zamode = ModeAuto; // 0

    switch (mode) {
    case ModeAuto:
        if (!QFileInfo::exists(zipPath))
            zamode = ModeWrite;
        else if (isZipFile(zipPath))
            zamode = ModeRead;
        break;
    case ModeRead:
        if (isZipFile(zipPath))
            zamode = ModeRead;
        break;
    case ModeWrite:
        zamode = ModeWrite;
        break;
    default:
        break;
    }

    if (zamode == 0) {
        qWarning() << WARNING_WRONGPATH << zipPath;
        return false;
    }

    // create and open a zip archive
    mz_zip_archive *pZip = new mz_zip_archive();
    QByteArray zipPathBytes = zipPath.toUtf8();
    const char* zapath = zipPathBytes.constData();

    // Here the <zamode> can be either ModeRead or ModeWrite
    bool success = (zamode == ModeWrite) ? mz_zip_writer_init_file(pZip, zapath, 0)
                                         : mz_zip_reader_init_file(pZip, zapath, 0);

    if (!success) {
        qWarning() << "QMicroz: Failed to open zip file:" << zipPath;
        delete pZip;
        return false;
    }

    m_archive = pZip;
    m_zip_path = zipPath;

    if (isModeReading()) {
        setOutputFolder(); // zip file's parent folder
    }

    return true;
}

bool QMicroz::setZipBuffer(const QByteArray &bufferedZip)
{
    if (!isArchive(bufferedZip)) {
        qWarning() << "QMicroz: The byte array is not zipped";
        return false;
    }

    // Close the currently opened archive first (clears the old m_buffered_zip too).
    closeArchive();

    // Take ownership of the bytes. Implicit sharing: no deep copy here,
    // just a refcount bump. The data now lives as long as this object.
    m_buffered_zip = bufferedZip;

    // create zip archive
    mz_zip_archive *pZip = new mz_zip_archive();

    // NB: init from m_buffered_zip, not from the argument — miniz stores this
    // exact pointer and reads through it for the whole archive lifetime.
    if (mz_zip_reader_init_mem(pZip, m_buffered_zip.constData(), m_buffered_zip.size(), 0)) {
        m_archive = pZip;
        return true;
    }

    qWarning() << "QMicroz: Failed to open buffered zip";
    delete pZip;
    m_buffered_zip.clear();   // roll back the ownership we took
    return false;
}

void QMicroz::setOutputFolder(const QString &outputFolder)
{
    if (outputFolder.isEmpty() && !m_zip_path.isEmpty()) {
        // set zip file's parent folder
        m_output_folder = QFileInfo(m_zip_path).absolutePath();
        return;
    }

    m_output_folder = outputFolder;
}

const QString& QMicroz::outputFolder() const
{
    if (m_output_folder.isEmpty())
        qWarning() << "QMicroz: No output folder.";

    return m_output_folder;
}

void QMicroz::closeArchive()
{
    if (!m_archive)
        return;

    mz_zip_archive *pZip = PZIP;

    if (isModeWriting())
        mz_zip_writer_finalize_archive(pZip);

    if (!mz_zip_end(pZip))
        qWarning() << "QMicroz: Failed to close archive.";

    delete pZip;
    m_archive = nullptr;
    m_zip_entries.clear();
    m_zip_path.clear();
    m_buffered_zip.clear();
    m_output_folder.clear();
}

bool QMicroz::addEntry(const QString &entryName, std::function<bool()> addFunc)
{
    if (entryName.isEmpty())
        return false;

    if (m_verbose)
        std::cout << "Adding: " << entryName.toStdString();

    if (m_zip_entries.contains(entryName)) {
        if (m_verbose)
            std::cout << CH_SPACE << RESULT_EXISTS << std::endl;
        return false;
    }

    if (!addFunc()) {
        if (m_verbose)
            std::cout << CH_SPACE << RESULT_FAILED << std::endl;
        return false;
    }

    if (m_verbose)
        std::cout << CH_SPACE << RESULT_OK << std::endl;

    m_zip_entries[entryName] = m_zip_entries.size();
    return true;
}

qint64 QMicroz::sizeCompressed() const
{
    return PZIP ? PZIP->m_archive_size : 0;
}

qint64 QMicroz::sizeUncompressed() const
{
    qint64 total_size = 0;

    for (int it = 0; it < count(); ++it) {
        total_size += sizeUncompressed(it);
    }

    return total_size;
}

const QString& QMicroz::zipFilePath() const
{
    return m_zip_path;
}

const ZipContents& QMicroz::contents()
{
    auto updateContents = [this] {
        m_zip_entries.clear();

        // iterating...
        for (int it = 0; it < count(); ++it) {
            const QString filename = name(it);
            if (!filename.isEmpty())
                m_zip_entries[filename] = it;
        }
    }; // lambda

    // not cached yet
    if (m_zip_entries.isEmpty() && isModeReading())
        updateContents();

    return m_zip_entries;
}

int QMicroz::count() const
{
    return mz_zip_reader_get_num_files(PZIP);
}

int QMicroz::findIndex(const QString &fileName)
{
    const ZipContents &entries = contents();

    // full path matching
    if (entries.contains(fileName))
        return entries.value(fileName);

    // deep search, matching only the name, e.g. "file.txt" for "folder/file.txt"
    if (!fileName.contains(s_sep)) {
        for (auto it = entries.constBegin(); it != entries.constEnd(); ++it) {
            if (isFileName(it.key())
                && fileName == QFileInfo(it.key()).fileName())
            {
                return it.value();
            }
        }
    }

    qDebug() << "QMicroz: Index not found:" << fileName;
    return -1;
}

bool QMicroz::isFolder(int index) const
{
    return isFolderName(name(index));
}

bool QMicroz::isFile(int index) const
{
    return isFileName(name(index));
}

QString QMicroz::name(int index) const
{
    mz_zip_archive_file_stat file_stat;
    if (mz_zip_reader_file_stat(PZIP, index, &file_stat))
        return file_stat.m_filename;

    return QString();
}

qint64 QMicroz::sizeCompressed(int index) const
{
    mz_zip_archive_file_stat file_stat;
    if (mz_zip_reader_file_stat(PZIP, index, &file_stat))
        return file_stat.m_comp_size;

    return 0;
}

qint64 QMicroz::sizeUncompressed(int index) const
{
    mz_zip_archive_file_stat file_stat;
    if (mz_zip_reader_file_stat(PZIP, index, &file_stat))
        return file_stat.m_uncomp_size;

    return 0;
}

QDateTime QMicroz::lastModified(int index) const
{
    qint64 sec = 0;

    mz_zip_archive_file_stat file_stat;
    if (mz_zip_reader_file_stat(PZIP, index, &file_stat))
        sec = file_stat.m_time;

    return sec > 0 ? QDateTime::fromSecsSinceEpoch(sec) : QDateTime();
}

bool QMicroz::addToZip(const QString &sourcePath)
{
    return addToZip(sourcePath, QFileInfo(sourcePath).fileName());
}

bool QMicroz::addToZip(const QString &sourcePath, const QString &entryName)
{
    if (!isModeWriting()) {
        qWarning() << WARNING_WRONGMODE;
        return false;
    }

    if (entryName.isEmpty() || !QFileInfo::exists(sourcePath)) {
        return false;
    }

    /* <source> is a path to the file on the file system.
     * <entry> its name or path inside the archive.
     */
    auto addFile = [this](const QString &source, const QString &entry) {
        mz_zip_archive *pZip = PZIP;

        std::function<bool()> func = [pZip, &source, &entry]() {
            QByteArray entryBytes = entry.toUtf8();
            QByteArray sourceBytes = source.toUtf8();

            return mz_zip_writer_add_file(pZip,                    // zip archive
                                          entryBytes.constData(),  // entry name/path inside the zip
                                          sourceBytes.constData(), // filesystem path
                                          NULL, 0,
                                          COMPLEVEL(QFileInfo(source).size()));
        };

        return this->addEntry(entry, func);
    }; // lambda addFile -> bool

    /* <entry> is a name or path of the folder inside the archive.
     * <modified> its last modified date; invalid QDateTime() to set current.
     */
    auto addFolder = [this](const QString &entry, const QDateTime &modified) {
        BufFile bf(toFolderName(entry), modified);
        return this->addToZip(bf);
    }; // lambda addFolder -> bool

    QFileInfo fi_source(sourcePath);

    if (fi_source.isFile()) {
        return addFile(sourcePath, entryName);
    } else if (fi_source.isDir()) {
        // adding the folder entry itself
        bool added = addFolder(entryName, fi_source.lastModified());

        // adding folder contents
        QDir dir(sourcePath);

        QDirIterator it(sourcePath,
                        QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot | QDir::Hidden | QDir::Readable,
                        QDirIterator::Subdirectories);

        while (it.hasNext()) {
            const QString fullPath = it.next();
            const QString relPath = joinPath(entryName, dir.relativeFilePath(fullPath));
            const QFileInfo &fi = it.fileInfo();

            if ((fi.isFile() && addFile(fullPath, relPath))
                || (fi.isDir() && addFolder(relPath, fi.lastModified())))
            {
                added = true;
            }
        }

        return added;
    }

    return false;
}

bool QMicroz::addToZip(const BufFile &bufFile)
{
    if (!isModeWriting()) {
        qWarning() << WARNING_WRONGMODE;
        return false;
    }

    mz_zip_archive *pZip = PZIP;

    std::function<bool()> func = [pZip, &bufFile]() {
        QByteArray entryNameBytes = bufFile.name.toUtf8();
        const QByteArray &data = isFolderName(bufFile.name) ? QByteArray() : bufFile.data;
        time_t modified = bufFile.modified.isValid() ? bufFile.modified.toSecsSinceEpoch() : 0;

        return mz_zip_writer_add_mem_ex_v2(pZip,
                                           entryNameBytes.constData(),          // entry name/path
                                           data.constData(),                    // file data
                                           data.size(),                         // file size
                                           NULL, 0,
                                           COMPLEVEL(data.size()),
                                           0, 0,
                                           modified > 0 ? &modified : NULL,     // last modified, NULL to set current time
                                           NULL, 0, NULL, 0);
    }; // lambda

    return addEntry(bufFile.name, func);
}

bool QMicroz::addToZip(const BufList &bufList)
{
    bool added = false;
    BufList::const_iterator it;

    for (it = bufList.constBegin(); it != bufList.constEnd(); ++it) {
        if (addToZip(BufFile(it.key(), it.value())))
            added = true;
    }

    return added;
}

bool QMicroz::extractAll()
{
    int num = 0;

    for (int i = 0; i < count(); ++i) {
        if (extractIndex(i))
            ++num;
    }

    return num > 0 && num == count();
}

bool QMicroz::extractIndex(int index)
{
    if (outputFolder().isEmpty())
        return false;

    const QString outputPath = joinPath(outputFolder(), name(index));

#if defined(CHECK_PATH_TRAVERSAL)
    const QString canonical = QFileInfo(outputPath).absolutePath();

    // Protection against placing a file outside the output folder.
    // E.g. "../../file" entry inside the archive.
    if (!canonical.startsWith(outputFolder())) {
        qWarning() << "QMicroz: Path traversal attempt blocked:" << name(index);
        return false;
    }
#endif

    return extractIndex(index, outputPath);
}

bool QMicroz::extractIndex(int index, const QString &outputPath)
{
    if (!isModeReading()) {
        qWarning() << WARNING_WRONGMODE;
        return false;
    }

    if (index == -1)
        return false;

    // the name is also a path inside the archive
    const QString filename = name(index);
    if (filename.isEmpty())
        return false;

    auto createFolder = [](const QString &path) {
        if (QFileInfo::exists(path) || QDir().mkpath(path))
            return true;

        qWarning() << "QMicroz: Failed to create directory:" << path;
        return false;
    }; // lambda createFolder -> bool

    if (isFileName(filename)) {
        if (m_verbose)
            std::cout << "Extracting: " << filename.toStdString();

        const QString parent_folder = QFileInfo(outputPath).absolutePath();

        // create parent folder on disk if not any
        if (!createFolder(parent_folder))
            return false;

        // extracting...
        QByteArray outputPathBytes = outputPath.toUtf8();
        bool res = mz_zip_reader_extract_to_file(PZIP, index, outputPathBytes.constData(), 0);

        if (m_verbose) {
            std::cout << CH_SPACE << (res ? RESULT_OK : RESULT_FAILED) << std::endl;
        } else if (!res) {
            qWarning() << "QMicroz: Failed to extract file:" << index << filename;
        }

        return res;
    }

    // <filename> is a folder entry
    return createFolder(outputPath);
}

bool QMicroz::extractFile(const QString &fileName)
{
    return extractIndex(findIndex(fileName));
}

bool QMicroz::extractFile(const QString &fileName, const QString &outputPath)
{
    return extractIndex(findIndex(fileName), outputPath);
}

bool QMicroz::extractFolder(const QString &folderName)
{
    if (outputFolder().isEmpty())
        return false;

    return extractFolder(folderName, joinPath(outputFolder(), folderName));
}

bool QMicroz::extractFolder(const QString &folderName, const QString &outputPath)
{
    bool extracted = false;
    QString folder_entry = toFolderName(folderName);
    const ZipContents &entries = contents();
    ZipContents::const_iterator it = entries.constBegin();

    for (; it != entries.constEnd(); ++it) {
        if (it.key().startsWith(folder_entry)) {
            // e.g. "folder_entry/file" --> "file"
            QString relPath = it.key().mid(folder_entry.size());

            if (extractIndex(it.value(), joinPath(outputPath, relPath)))
                extracted = true;
        }
    }

    return extracted;
}

BufList QMicroz::extractToBuf()
{
    if (!isModeReading()) {
        qWarning() << WARNING_WRONGMODE;
        return BufList();
    }

    BufList res;
    const ZipContents &entries = contents();

    // extracting...
    ZipContents::const_iterator it = entries.constBegin();
    for (; it != entries.constEnd(); ++it) {
        res[it.key()] = extractData(it.value());
    }

    return res;
}

BufFile QMicroz::extractToBuf(int index) const
{
    if (!isModeReading()) {
        qWarning() << WARNING_WRONGMODE;
        return BufFile();
    }

    const QString entryName = name(index);
    if (entryName.isEmpty())
        return BufFile();

    BufFile bufFile(entryName);
    bufFile.data = extractData(index);
    bufFile.modified = lastModified(index);

    return bufFile;
}

BufFile QMicroz::extractFileToBuf(const QString &fileName)
{
    return extractToBuf(findIndex(fileName));
}

QByteArray QMicroz::extractData(int index) const
{
    // Pointer to data
    QByteArray extrRef = extractDataRef(index);

    if (extrRef.isNull())
        return QByteArray();

    // Copy data
    QByteArray extrCopy(extrRef.constData(), extrRef.size());

    // Clear extracted from the heap
    free((void*)extrRef.constData());

    return extrCopy;
}

QByteArray QMicroz::extractDataRef(int index) const
{
    if (!isModeReading()) {
        qWarning() << WARNING_WRONGMODE;
        return QByteArray();
    }

    /* When extracting a folder, the <mz_zip_reader_extract_to_heap>
     * returns an empty array, but not a null pointer.
     * So for convenience, at the moment we return a null array for folders.
     * QByteArray().isNull();   // returns true
     * QByteArray("").isNull(); // returns false
     */
    if (isFolder(index))
        return QByteArray();

    if (m_verbose)
        std::cout << "Extracting: " << name(index).toStdString();

    // extracting...
    size_t data_size = 0;
    char *ch_data = (char*)mz_zip_reader_extract_to_heap(PZIP, index, &data_size, 0);

    // Pointer to the data in the QByteArray.
    // The Data should be deleted on the caller side: free((void*)ba.constData());
    QByteArray extracted = ch_data ? QByteArray::fromRawData(ch_data, data_size) : QByteArray();

    if (m_verbose)
        std::cout << CH_SPACE << (ch_data ? RESULT_OK : RESULT_FAILED) << std::endl;

    return extracted;
}


/*** STATIC functions ***/
bool QMicroz::extract(const QString &zip_path)
{
    // extract to parent folder
    return extract(zip_path, QFileInfo(zip_path).absolutePath());
}

bool QMicroz::extract(const QString &zip_path, const QString &output_folder)
{
    QMicroz qmz(zip_path, ModeRead);
    if (!qmz)
        return false;

    qmz.setOutputFolder(output_folder);
    return qmz.extractAll();
}

/*** Compress ***/
bool QMicroz::compress(const QString &path)
{
    QFileInfo fi(path);

    if (!fi.isFile() && !fi.isDir()) {
        qWarning() << WARNING_WRONGPATH << path;
        return false;
    }

    const QString base_name = fi.isFile() ? fi.completeBaseName() : fi.fileName();
    const QString zip_name = base_name + s_zip_ext;
    const QString zip_path = joinPath(fi.absolutePath(), zip_name);

    return compress(path, zip_path);
}

bool QMicroz::compress(const QStringList &paths)
{
    if (paths.isEmpty())
        return false;

    const QString root_folder = QFileInfo(paths.first()).absolutePath();
    const QString zip_name = QFileInfo(root_folder).fileName() + s_zip_ext;
    const QString zip_path = joinPath(root_folder, zip_name);

    return compress(paths, zip_path);
}

bool QMicroz::compress(const QString &source_path, const QString &zip_path)
{
    if (!QFileInfo::exists(source_path)) {
        qWarning() << WARNING_WRONGPATH << source_path;
        return false;
    }

    if (QFileInfo(source_path) == QFileInfo(zip_path)) {
        qWarning() << "QMicroz: Source and output are the same file:" << source_path;
        return false;
    }

    QMicroz qmz(zip_path, ModeWrite);

    return qmz && qmz.addToZip(source_path);
}

bool QMicroz::compress(const QStringList &paths, const QString &zip_path)
{
    if (paths.isEmpty()) {
        qWarning() << WARNING_NOINPUTDATA;
        return false;
    }

    /* At the moment we consider the parent folder of the first item in the list as the relative Root.
     * Archive entries are created relative to this root.
     * Paths from the list which do not have a common root are placed at the archive's root.
     *
     * TODO: a smarter function for parsing paths and building internal entries based on multiple roots is needed.
     */
    const QString root = QFileInfo(paths.first()).absolutePath();
    QDir dir(root);

    QMicroz qmz(zip_path, ModeWrite);
    if (!qmz)
        return false;

    // process
    for (const QString &path : paths) {
        QString relPath = path.startsWith(root) ? dir.relativeFilePath(path)
                                                : QFileInfo(path).fileName();

        if (!qmz.addToZip(path, relPath))
            qWarning() << "QMicroz: Unable to add:" << path;
    }

    return qmz.count() > 0;
}

bool QMicroz::compress(const BufList &buf_list, const QString &zip_path)
{
    if (buf_list.isEmpty()) {
        qWarning() << WARNING_NOINPUTDATA;
        return false;
    }

    QMicroz qmz(zip_path, ModeWrite);

    return qmz && qmz.addToZip(buf_list);
}

bool QMicroz::compress(const BufFile &buf_file, const QString &zip_path)
{
    if (!buf_file) {
        qWarning() << WARNING_NOINPUTDATA;
        return false;
    }

    QMicroz qmz(zip_path, ModeWrite);

    return qmz && qmz.addToZip(buf_file);
}

bool QMicroz::compress(const QString &file_name,
                       const QByteArray &file_data,
                       const QString &zip_path)
{
    BufFile buf_file(file_name, file_data);

    return compress(buf_file, zip_path);
}

/*** Additional ***/
bool QMicroz::isArchive(const QByteArray &data)
{
    return data.startsWith("PK");
}

bool QMicroz::isZipFile(const QString &filePath)
{
    QFile file(filePath);
    return file.open(QFile::ReadOnly) && isArchive(file.read(2));
}

QString QMicroz::joinPath(const QString &abs_path, const QString &rel_path)
{
    auto isSep = [] (QChar ch) { return ch == '/' || ch == '\\'; };

    const bool s1Ends = !abs_path.isEmpty() && isSep(abs_path.back());
    const bool s2Starts = !rel_path.isEmpty() && isSep(rel_path.front());

    if (s1Ends && s2Starts) {
        QStringView chopped = QStringView(abs_path).left(abs_path.size() - 1);
        return chopped % rel_path;
    }

    if (s1Ends || s2Starts)
        return abs_path + rel_path;

    return abs_path % s_sep % rel_path;
}

/*** OBSOLETE ***/
bool QMicroz::compress_here(const QString &path)
{
    return compress(path);
}

bool QMicroz::compress_here(const QStringList &paths)
{
    return compress(paths);
}

bool QMicroz::compress_file(const QString &source_path)
{
    return compress(source_path);
}

bool QMicroz::compress_file(const QString &source_path, const QString &zip_path)
{
    return compress(source_path, zip_path);
}

bool QMicroz::compress_folder(const QString &source_path)
{
    return compress(source_path);
}

bool QMicroz::compress_folder(const QString &source_path, const QString &zip_path)
{
    return compress(source_path, zip_path);
}

bool QMicroz::compress_list(const QStringList &paths, const QString &zip_path)
{
    return compress(paths, zip_path);
}

bool QMicroz::compress_buf(const BufList &buf_data, const QString &zip_path)
{
    return compress(buf_data, zip_path);
}

bool QMicroz::compress_buf(const QByteArray &data, const QString &file_name, const QString &zip_path)
{
    return compress(file_name, data, zip_path);
}
