#include "ModelConvert.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>

#include <algorithm>

namespace ModelConvert {
namespace {

// "3.10" is newer than "3.6"
QStringList newestFirst(QStringList names)
{
    auto number = [](const QString& s) {
        const auto m = QRegularExpression("(\\d+)(?:\\.(\\d+))?\\D*$").match(s);
        return m.captured(1).toInt() * 1000 + m.captured(2).toInt();
    };
    std::sort(names.begin(), names.end(), [&](const QString& a, const QString& b) { return number(a) > number(b); });
    return names;
}

QStringList programFolders()
{
    QStringList out;
    const QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    for (const char* v : {"ProgramW6432", "ProgramFiles"})
        if (const QString s = QDir::fromNativeSeparators(env.value(v)); !s.isEmpty() && !out.contains(s))
            out << s;
    return out;
}

QString inFolders(const QString& maker, const QString& pattern, const QString& file)
{
    for (const QString& base : programFolders()) {
        const QDir dir(base + "/" + maker);
        for (const QString& n : newestFirst(dir.entryList({pattern}, QDir::Dirs | QDir::NoDotAndDotDot)))
            if (const QString p = dir.filePath(n + "/" + file); QFileInfo(p).isFile())
                return p;
    }
    return {};
}

bool write(const QString& path, const QByteArray& text)
{
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(text) == text.size();
}

// The places go to the scripts through the environment, never as part of the script.
const char* kBlender = R"PY(
import bpy, os
out = os.environ["PEP_MODEL_OUT"]
wanted = dict(filepath=out, export_format="GLB", export_apply=True, export_yup=True, export_animations=False,
              export_skins=False, export_morph=False, export_cameras=False, export_lights=False, use_visible=True)
known = bpy.ops.export_scene.gltf.get_rna_type().properties.keys()
bpy.ops.export_scene.gltf(**{k: v for k, v in wanted.items() if k in known})
)PY";

const char* kMax = R"MS(
(
    local env = dotNetClass "System.Environment"
    local from = env.GetEnvironmentVariable "PEP_MODEL_IN"
    local to = env.GetEnvironmentVariable "PEP_MODEL_OUT"
    setVRayMessages = undefined
    if (loadMaxFile from useFileUnits:true quiet:true) do
    (
        FBXExporterSetParam "Animation" false
        FBXExporterSetParam "Cameras" false
        FBXExporterSetParam "Lights" false
        FBXExporterSetParam "EmbedTextures" false
        FBXExporterSetParam "SmoothingGroups" true
        FBXExporterSetParam "UpAxis" "Y"
        exportFile to #noPrompt using:FBXEXP
    )
)
)MS";

} // namespace

QString program(const QString& which)
{
    if (which == "blender") {
        if (const QString p = qEnvironmentVariable("PEP_BLENDER"); !p.isEmpty())
            return QFileInfo(p).isFile() ? p : QString();
        if (const QString p = inFolders("Blender Foundation", "Blender*", "blender.exe"); !p.isEmpty())
            return p;
        for (const QString& base : {qEnvironmentVariable("ProgramFiles(x86)"), qEnvironmentVariable("ProgramFiles")})
            if (const QString p = QDir::fromNativeSeparators(base) + "/Steam/steamapps/common/Blender/blender.exe"; !base.isEmpty() && QFileInfo(p).isFile())
                return p;
        return QStandardPaths::findExecutable("blender");
    }
    if (which == "3dsmax") {
        if (const QString p = qEnvironmentVariable("PEP_3DSMAX"); !p.isEmpty())
            return QFileInfo(p).isFile() ? p : QString();
        return inFolders("Autodesk", "3ds Max 20*", "3dsmaxbatch.exe"); // (comes with every version since 2019)
    }
    return {};
}

QString programName(const QString& which) { return which == "3dsmax" ? QStringLiteral("3ds Max") : QStringLiteral("Blender"); }

bool canConvert(const QString& path, const QString& which)
{
    const QString s = QFileInfo(path).suffix().toLower();
    return (which == "blender" && s == "blend") || (which == "3dsmax" && s == "max");
}

QString convert(const QString& path, const QString& which, const QString& folder, QString* error, const std::function<bool()>& waiting)
{
    const QString exe = program(which), name = programName(which);
    auto fail = [&](const QString& why) {
        if (error)
            *error = why;
        return QString();
    };
    if (exe.isEmpty())
        return fail(name + " was not found on this computer.");
    const bool blender = which == "blender";
    const QString out = QDir(folder).filePath(blender ? "model.glb" : "model.fbx"), script = QDir(folder).filePath(blender ? "export.py" : "export.ms");
    if (!write(script, blender ? kBlender : kMax))
        return fail("The folder for temporary files can't be written to.");
    QProcess p;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("PEP_MODEL_IN", QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath()));
    env.insert("PEP_MODEL_OUT", QDir::toNativeSeparators(out));
    p.setProcessEnvironment(env);
    p.setWorkingDirectory(folder);
    p.setProcessChannelMode(QProcess::MergedChannels);
    p.setStandardInputFile(QProcess::nullDevice());
    // (scripts inside the .blend file are not run)
    p.start(exe, blender ? QStringList{"--background", "--factory-startup", "--disable-autoexec", QFileInfo(path).absoluteFilePath(), "--python-exit-code", "3", "--python", script}
                         : QStringList{QDir::toNativeSeparators(script), "-v", "3"});
    if (!p.waitForStarted(15000))
        return fail(name + " could not be started.");
    QByteArray said;
    while (!p.waitForFinished(60)) {
        said = (said + p.readAll()).right(4000);
        if (p.state() == QProcess::NotRunning)
            break;
        if (waiting && !waiting()) {
            p.kill();
            p.waitForFinished(5000);
            return fail(QString());
        }
    }
    said = (said + p.readAll()).right(4000);
    if (!QFileInfo(out).isFile() || QFileInfo(out).size() < 100)
        return fail(name + " could not write the model." + (said.trimmed().isEmpty() ? QString() : "\n\n" + QString::fromLocal8Bit(said.trimmed().split('\n').last().trimmed().left(300))));
    return out;
}

} // namespace ModelConvert
