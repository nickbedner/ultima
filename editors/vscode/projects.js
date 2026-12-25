'use strict';
const fs = require('node:fs/promises');
const path = require('node:path');

const templates = Object.freeze([
  { id: 'console', label: 'Console application', description: 'One Ultima source file' },
  { id: 'multi', label: 'Multi-file application', description: 'Two translation units and a shared header' },
]);

function validateName(name) {
  if (typeof name !== 'string' || !/^[A-Za-z0-9][A-Za-z0-9_-]{0,63}$/.test(name) ||
      /^(?:con|prn|aux|nul|com[0-9]|lpt[0-9])$/i.test(name)) {
    throw new Error('Use 1–64 ASCII letters, digits, hyphens or underscores, starting with a letter or digit. Avoid Windows device names.');
  }
  return name;
}

function projectFiles(template, name) {
  validateName(name);
  if (!templates.some(t => t.id === template)) throw new Error('Unknown Ultima project template.');
  const multi = template === 'multi';
  const sources = multi ? ['src/main.ult', 'src/math.ult'] : ['src/main.ult'];
  const files = {
    '.gitignore': '.ultima-development-*\n.ultima-debug-*\n.ultima-release-*\n.ultima-debug/\n.ultima-build/\n',
    '.vscode/settings.json': JSON.stringify({
      'ultima.build.backend': 'native',
      'ultima.build.configuration': 'Development',
      'ultima.build.sources': sources,
    }, null, 2) + '\n',
    'README.md': `# ${name}\n\nOpen this project folder in VS Code with the Ultima extension installed.\n` +
      'Install or configure the matching Ultima and UltimaBuild executables.\n' +
      'Trust the folder only if you trust its contents.\n\n' +
      'Use **Ultima: Build** or **Ultima: Build and Run** from the command palette.\n' +
      'Build settings are in `.vscode/settings.json`; generated executables are ignored by Git.\n' +
      'When adding a translation unit, add its path to `ultima.build.sources`.\n',
    'src/main.ult': multi ? 'include "math.hult";\n\ni64 main() {\n  print(add(2, 3));\n  return 0;\n}\n' : 'i64 main() {\n  print(42);\n  return 0;\n}\n',
  };
  if (multi) {
    files['src/math.hult'] = 'i32 add(i32 a, i32 b);\n';
    files['src/math.ult'] = 'include "math.hult";\n\ni32 add(i32 a, i32 b) {\n  return a + b;\n}\n';
  }
  return files;
}

async function createProject(parent, name, template) {
  const files = projectFiles(template, name);
  if (typeof parent !== 'string' || !path.isAbsolute(parent)) throw new Error('Choose an absolute local parent folder.');
  const base = await fs.realpath(parent);
  if (!(await fs.stat(base)).isDirectory()) throw new Error('Choose an existing parent directory.');
  const root = path.join(base, name);
  if (/\$\{|[\0\r\n]/.test(root)) throw new Error('Project path contains unsupported task characters.');
  // Exclusive root creation, even if the existing path is an empty directory,
  // symlink, or file. Never merge into or overwrite an existing project.
  try { await fs.mkdir(root); }
  catch (error) {
    if (error.code === 'EEXIST') throw new Error('A file or folder with that project name already exists. Choose another name.');
    throw error;
  }
  try {
    await fs.mkdir(path.join(root, '.vscode'));
    await fs.mkdir(path.join(root, 'src'));
    for (const [relative, text] of Object.entries(files)) {
      await fs.writeFile(path.join(root, relative), text, { encoding: 'utf8', flag: 'wx' });
    }
  } catch (error) {
    // Avoid recursively deleting a directory that may now contain user files.
    throw new Error(`Project creation stopped. Partial files may remain at ${root}. ${error.message}`);
  }
  return { root, entry: path.join(root, 'src', 'main.ult') };
}

function register_projects(vscode, context, create = createProject) {
  let running = false;
  const trusted = () => vscode.workspace.isTrusted === true &&
    !vscode.env?.remoteName && !(vscode.workspace.workspaceFolders ?? []).some(f => f.uri.scheme !== 'file');
  async function newProject() {
    if (running) return;
    if (!trusted()) { vscode.window.showWarningMessage('Create Ultima projects in a trusted local window.'); return; }
    running = true;
    try {
      const template = await vscode.window.showQuickPick(templates, { placeHolder: 'Choose an Ultima project template' });
      if (!template) return;
      const folders = await vscode.window.showOpenDialog({ canSelectFiles: false, canSelectFolders: true,
        canSelectMany: false, openLabel: 'Select project parent folder' });
      if (!folders?.length) return;
      if (folders.length !== 1 || folders[0].scheme !== 'file') throw new Error('Choose one local parent folder.');
      const name = await vscode.window.showInputBox({ prompt: 'Name of the new project folder',
        placeHolder: 'my-game', validateInput(value) { try { validateName(value); } catch (e) { return e.message; } } });
      if (name === undefined) return;
      if (!trusted()) throw new Error('Workspace trust or location changed before project creation.');
      const result = await create(folders[0].fsPath, name, template.id);
      const choice = await vscode.window.showInformationMessage(`Ultima project created at ${result.root}`, 'Open in New Window', 'Open Source');
      if (choice === 'Open in New Window') await vscode.commands.executeCommand('vscode.openFolder', vscode.Uri.file(result.root), { forceNewWindow: true });
      if (choice === 'Open Source') await vscode.window.showTextDocument(vscode.Uri.file(result.entry));
    } catch (error) { vscode.window.showErrorMessage('Ultima: ' + error.message); }
    finally { running = false; }
  }
  context.subscriptions.push(vscode.commands.registerCommand('ultima.newProject', newProject),
    vscode.commands.registerCommand('ultima.openCompilerSettings', () =>
      vscode.commands.executeCommand('workbench.action.openSettings', 'ultima.diagnostics.compilerPath')));
}
module.exports = { templates, validateName, projectFiles, createProject, register_projects };
