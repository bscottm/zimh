// Upload each package file in build/artifacts as its own, un-zipped
// GitHub Actions artifact (e.g. a .deb stays a .deb, a .msi stays a .msi).
//
// Environment:
//   GITHUB_WORKSPACE      checkout directory (set by Actions)
//   ARTIFACT_PREFIX       only upload files with this name prefix
//                         (default "zimh-")
//   ARTIFACT_RETENTION    retention in days (default: repository setting)

import { DefaultArtifactClient } from '@actions/artifact';
import fs from 'node:fs';
import path from 'node:path';

const prefix = process.env.ARTIFACT_PREFIX ?? 'zimh-';
const retentionDays = Number(process.env.ARTIFACT_RETENTION ?? 0);

// Return the names of the regular files directly in dir whose names
// start with prefix. Subdirectories (such as _CPack_Packages) are
// not files, so they are skipped without being searched.
function collectFiles(dir, prefix) {
  return fs
    .readdirSync(dir, { withFileTypes: true })
    .filter((entry) => entry.isFile() && entry.name.startsWith(prefix))
    .map((entry) => entry.name)
    .sort();
}

// Upload every matching file. With skipArchive the artifact name is
// the file name and compression is not applied, so each upload must
// be exactly one file. Fails if nothing matches or any upload fails.
async function main() {
  const workspace = process.env.GITHUB_WORKSPACE;
  if (!workspace) {
    throw new Error('GITHUB_WORKSPACE is not set');
  }

  const dir = path.join(workspace, 'build', 'artifacts');
  const files = collectFiles(dir, prefix);
  if (files.length === 0) {
    throw new Error(`No "${prefix}*" files found in ${dir}`);
  }

  const client = new DefaultArtifactClient();
  for (const name of files) {
    const options = { skipArchive: true };
    if (retentionDays > 0) {
      options.retentionDays = retentionDays;
    }

    const { id } = await client.uploadArtifact(
      name, [path.join(dir, name)], dir, options);
    console.log(`Uploaded ${name} (artifact id ${id})`);
  }
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
