'use strict';

const fs = require('node:fs/promises');
const os = require('node:os');
const path = require('node:path');
const { execFile } = require('node:child_process');
const {lifetimeFor}=require('./lifetime');

const { parse_json_diagnostics, find_compiler } = require('./diagnostics');
const { toDiagnostic, registerFixes } = require('./client/compiler-diagnostics');
const { managedCompiler } = require('./toolchain');

function create_checker(vscode, context, bridge) {
  const collection = vscode.languages.createDiagnosticCollection('ultima');
  const output = vscode.window.createOutputChannel('Ultima');
  const lifetime = lifetimeFor(context);
  const states = new Map();
  let missing_compiler_reported = false;
  let disposed = false;
  let clearFixTickets = () => {};

  function state_for(document) {
    const key = document.uri.toString();
    if (!states.has(key))
      states.set(key, { generation: 0, timer: null, process: null });
    return states.get(key);
  }

  function cancel(state) {
    state.generation++;
    state.native = null;
    clearFixTickets();
    state.abort?.abort();
    state.abort = null;
    if (state.timer !== null) {
      clearTimeout(state.timer);
      state.timer = null;
    }
    if (state.process) {
      try { state.process.kill('SIGKILL'); } catch { /* Already exited. */ }
      state.process = null;
    }
  }

  function compiler_for(document) {
    const config = vscode.workspace.getConfiguration('ultima.diagnostics', document.uri);
    const configured_path = config.get('compilerPath', '').trim();
    return find_compiler(
      vscode.workspace.workspaceFolders,
      context.extensionPath,
      configured_path,
      document.uri.scheme === 'file' ? document.uri.fsPath : '',
      process.env, managedCompiler(context)
    );
  }

  async function check(document, generation, state, manual) {
    if (disposed || generation !== state.generation || vscode.workspace.isTrusted === false) return;
    const source = document.getText();
    const compiler = compiler_for(document);
    if (!compiler) {
      collection.delete(document.uri);
      if (!missing_compiler_reported) {
        output.appendLine('Ultima compiler not found. Add it to PATH, build Ultima, or set ultima.diagnostics.compilerPath.');
        missing_compiler_reported = true;
      }
      if (manual)
        vscode.window.showWarningMessage('Ultima compiler not found. Run Ultima: Install Compiler, build Ultima or set ultima.diagnostics.compilerPath.');
      return;
    }
    missing_compiler_reported = false;

    const active = () => !disposed && generation === state.generation && vscode.workspace.isTrusted !== false;
    if (bridge?.enabled(document)) {
      const controller = new AbortController(); state.abort = controller;
      const token = { get isCancellationRequested() { return controller.signal.aborted; },
        onCancellationRequested(fn) {
          controller.signal.addEventListener('abort', fn, { once: true });
          return { dispose: () => controller.signal.removeEventListener('abort', fn) };
        } };
      const snapshot = vscode.workspace.textDocuments.filter(d => d.languageId === 'ultima' && d.uri.scheme === 'file').map(d => [d, d.version]);
      const same = () => active() && snapshot.every(([d, v]) => d.version === v && vscode.workspace.textDocuments.includes(d)) &&
        snapshot.length === vscode.workspace.textDocuments.filter(d => d.languageId === 'ultima' && d.uri.scheme === 'file').length;
      try {
        const items = await bridge.query('diagnostics', document, undefined, token, () => !same());
        if (!active()) return;
        if (same() && Array.isArray(items)) {
          const diagnostics = items.map(item => toDiagnostic(vscode, item));
          collection.set(document.uri, diagnostics);
          state.native = { items, diagnostics, same, bridgeGeneration: bridge.generation };
          if (manual) vscode.window.showInformationMessage(diagnostics.length ? `Ultima found ${diagnostics.length} issue(s).` : 'Ultima check passed.');
          return;
        }
      } catch (error) { if (active()) output.appendLine(`Native diagnostics unavailable: ${error.message}`); }
      finally { if (state.abort === controller) state.abort = null; }
      if (!active()) return;
    }
    let temp_dir;
    try {
      // An unsaved editor buffer needs a real .ult file for --check.
      // Each invocation gets a private directory and is removed in finally.
      temp_dir = await fs.mkdtemp(path.join(os.tmpdir(), 'ultima-check-'));
      const input = path.join(temp_dir, 'editor.ult');
      await fs.writeFile(input, source, 'utf8');
      if (disposed || generation !== state.generation || vscode.workspace.isTrusted === false)
        return;

      const result = await new Promise(resolve => {
        const args = ['--check', '-c', '--diagnostic-format=json', input];
        if (document.uri.scheme === 'file') args.push('--source-path', document.uri.fsPath);
        const child = execFile(compiler, args, {
          cwd: temp_dir,
          windowsHide: true,
          timeout: 15000,
          killSignal: 'SIGKILL',
          maxBuffer: 8 * 1024 * 1024
        }, (error, stdout, stderr) => {
          if (state.process === child)
            state.process = null;
          resolve({ error, stdout, stderr });
        });
        state.process = child;
      });

      if (disposed || generation !== state.generation || vscode.workspace.isTrusted === false)
        return;

      let problems;
      try {
        const root_file = document.uri.scheme === 'file' ? document.uri.fsPath : input;
        const raw = JSON.parse(result.stdout);
        const other = raw.diagnostics.filter(item => item.file !== root_file);
        for (const item of other) output.appendLine(`${item.file}:${item.range.start.line}:${item.range.start.column}: ${item.message}`);
        problems = parse_json_diagnostics(JSON.stringify({...raw, diagnostics: raw.diagnostics.filter(item => item.file === root_file)}), source);
        if (other.length && !problems.length) {
          collection.delete(document.uri);
          if (manual) vscode.window.showWarningMessage('Ultima found an error in an included file. See Output > Ultima.');
          return;
        }
      } catch (error) {
        // An older compiler, missing DLL, crash, or malformed response should
        // never become a misleading red underline in user source code.
        output.appendLine(`Ultima JSON diagnostic protocol error: ${error.message}`);
        if (result.error)
          output.appendLine(`Compiler exit: ${result.error.message}`);
        if (result.stderr)
          output.appendLine(result.stderr);
        output.appendLine('Rebuild Ultima and verify --check --diagnostic-format=json works.');
        collection.delete(document.uri);
        if (manual)
          vscode.window.showErrorMessage('Ultima check failed. See Output > Ultima.');
        return;
      }
      const diagnostics = problems.map(problem => {
        const range = new vscode.Range(
          new vscode.Position(problem.line, problem.start),
          new vscode.Position(problem.endLine, problem.end)
        );
        const diagnostic = new vscode.Diagnostic(
          range,
          problem.message,
          problem.severity === 'warning'
            ? vscode.DiagnosticSeverity.Warning
            : vscode.DiagnosticSeverity.Error
        );
        diagnostic.source = 'Ultima';
        return diagnostic;
      });

      if (result.error && diagnostics.length === 0) {
        // A missing DLL, timeout, or crashed compiler is not a source error.
        output.appendLine(`Ultima check failed: ${result.error.message}`);
        if (result.stderr)
          output.appendLine(result.stderr);
        collection.delete(document.uri);
        if (manual)
          vscode.window.showErrorMessage('Ultima check failed. See Output > Ultima.');
        return;
      }

      collection.set(document.uri, diagnostics);
      if (manual)
        vscode.window.showInformationMessage(
          diagnostics.length ? `Ultima found ${diagnostics.length} issue(s).` : 'Ultima check passed.'
        );
    } catch (error) {
      if (!disposed && generation === state.generation) {
        collection.delete(document.uri);
        output.appendLine(`Ultima check failed: ${error.message}`);
        if (manual)
          vscode.window.showErrorMessage('Ultima check failed. See Output > Ultima.');
      }
    } finally {
      if (temp_dir) {
        try {
          await fs.rm(temp_dir, { recursive: true, force: true });
        } catch (error) {
          if (!disposed) output.appendLine(`Unable to remove Ultima temporary check file: ${error.message}`);
        }
      }
    }
  }

  function schedule(document, manual = false) {
    if (disposed || lifetime.token.isCancellationRequested || !document || document.languageId !== 'ultima')
      return;

    const state = state_for(document);
    cancel(state);
    if (vscode.workspace.isTrusted === false || !['file', 'untitled'].includes(document.uri.scheme)) {
      collection.delete(document.uri);
      if (manual) vscode.window.showWarningMessage('Ultima checks require a trusted workspace and a local or untitled file.');
      return;
    }
    const config = vscode.workspace.getConfiguration('ultima.diagnostics', document.uri);
    if (!config.get('enabled', true) && !manual) {
      collection.delete(document.uri);
      return;
    }

    const generation = state.generation;
    const debounce_ms = manual ? 0 : Math.max(0, Math.min(5000, config.get('debounceMs', 350)));
    state.timer = setTimeout(() => {
      state.timer = null;
      void lifetime.track(check(document, generation, state, manual));
    }, debounce_ms);
  }

  function refreshNativeOthers(changed) {
    if (!bridge || changed.languageId !== 'ultima' || changed.uri.scheme !== 'file') return;
    for (const doc of vscode.workspace.textDocuments) {
      if (doc !== changed && bridge.enabled(doc)) schedule(doc);
    }
  }
  const currentFix = (doc, state, record) => !disposed && state.native === record && record.same() &&
    bridge.enabled(doc) && bridge.generation === record.bridgeGeneration && states.get(doc.uri.toString()) === state;
  if (bridge && vscode.languages.registerCodeActionsProvider) clearFixTickets = registerFixes(vscode, context, bridge, states, currentFix);
  const subscriptions = [
    collection,
    output,
    vscode.workspace.onDidOpenTextDocument(document => { schedule(document); refreshNativeOthers(document); }),
    vscode.workspace.onDidChangeTextDocument(event => { schedule(event.document); refreshNativeOthers(event.document); }),
    vscode.workspace.onDidSaveTextDocument(document => { schedule(document); refreshNativeOthers(document); }),
    vscode.workspace.onDidCloseTextDocument(document => {
      const key = document.uri.toString();
      const state = states.get(key);
      if (state) {
        cancel(state);
        states.delete(key);
      }
      collection.delete(document.uri);
      refreshNativeOthers(document);
    }),
    vscode.workspace.onDidChangeConfiguration(event => {
      if (event.affectsConfiguration('ultima.diagnostics') || event.affectsConfiguration('ultima.intellisense')) {
        for (const document of vscode.workspace.textDocuments)
          schedule(document);
      }
    }),
    vscode.commands.registerCommand('ultima.checkCurrentFile', () => {
      const document = vscode.window.activeTextEditor?.document;
      if (document && document.languageId === 'ultima')
        schedule(document, true);
      else
        vscode.window.showInformationMessage('Open an Ultima (.ult) file to check it.');
    })
  ];

  if (vscode.workspace.onDidGrantWorkspaceTrust)
    subscriptions.push(vscode.workspace.onDidGrantWorkspaceTrust(() => {
      for (const document of vscode.workspace.textDocuments) schedule(document);
    }));

  for (const subscription of subscriptions)
    context.subscriptions.push(subscription);

  for (const document of vscode.workspace.textDocuments)
    schedule(document);

  function shutdown() {
    if (disposed) return;
    disposed = true;
    for (const state of states.values()) cancel(state);
    states.clear();
  }
  const shutdownSubscription = lifetime.token.onCancellationRequested(shutdown);
  context.subscriptions.push({dispose(){shutdownSubscription.dispose();shutdown();}});
  return () => { for (const document of vscode.workspace.textDocuments) schedule(document); };
}

module.exports = { create_checker };
