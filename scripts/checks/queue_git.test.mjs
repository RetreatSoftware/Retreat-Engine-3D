import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";

import { refreshStaleLineEndings } from "./queue_git.mjs";

test("a file left CRLF by a checkout older than the eol=lf attribute is checked out again with LF", () => {
  const repo = mkdtempSync(join(tmpdir(), "queue-git-eol-"));
  const git = (...args) => execFileSync("git", ["-c", "user.name=t", "-c", "user.email=t@t", ...args], { cwd: repo, windowsHide: true });
  try {
    git("init", "--quiet");
    git("config", "core.autocrlf", "true");
    writeFileSync(join(repo, "a.cpp"), "int a;\n");
    git("add", "-A");
    git("commit", "--quiet", "-m", "a");
    rmSync(join(repo, "a.cpp"));
    git("checkout", "--", "a.cpp");
    assert.equal(readFileSync(join(repo, "a.cpp"), "utf8"), "int a;\r\n");
    writeFileSync(join(repo, ".gitattributes"), "* text=auto eol=lf\n");
    git("add", ".gitattributes");
    git("commit", "--quiet", "-m", "attributes");
    refreshStaleLineEndings(repo);
    assert.equal(readFileSync(join(repo, "a.cpp"), "utf8"), "int a;\n");
  } finally {
    rmSync(repo, { recursive: true, force: true });
  }
});
