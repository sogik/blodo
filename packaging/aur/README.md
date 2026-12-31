# blodo-bin in the AUR

This directory is the template of the AUR package. `.github/workflows/aur.yml`
rewrites `pkgver` and the two `sha256sums_*` from the release's `SHA256SUMS.txt`,
regenerates `.SRCINFO` with `makepkg` and pushes to
`ssh://aur@aur.archlinux.org/blodo-bin.git`. It runs whenever a release is
**published** (drafts and pull requests never touch the AUR), and by hand
against a tag with *Run workflow*. Until the secrets exist it does nothing and
prints a notice, so the workflow can sit in the repository safely.

## One-time setup

1. **AUR account.** New registrations are closed site-wide for now (after the
   malicious-packages incident of June 2026); the reopening is announced on the
   [aur-general](https://lists.archlinux.org/listinfo/aur-general) mailing list
   and on [archlinux.org/news](https://archlinux.org/news/). There is no manual
   queue while it is closed.
2. **Deploy key.** Generate one key just for the automation:

   ```sh
   ssh-keygen -t ed25519 -C "aur-deploy" -f ~/.ssh/aur_deploy
   ```

   Log in to the AUR and paste the contents of `~/.ssh/aur_deploy.pub` under
   *My preferences* → *SSH Public Keys*.
3. **GitHub secrets** (*Settings* → *Secrets and variables* → *Actions*):
   - `AUR_SSH_PRIVATE_KEY`: the whole private key, `~/.ssh/aur_deploy`,
     including the `-----BEGIN`/`-----END` lines.
   - `AUR_USERNAME`: the AUR username.
   - `AUR_EMAIL`: the email registered with the AUR account; aurweb checks the
     committer email of the push against it.
4. **Maintainer.** Put your name and email in the `# Maintainer:` line of the
   `PKGBUILD` if you want the package page to show them.

## The first push

With the setup above done, either run the workflow by hand (*AUR* → *Run
workflow*, tag `v0.4.0`), publish the next release and let it follow, or do it
by hand in a minute:

```sh
git clone ssh://aur@aur.archlinux.org/blodo-bin.git || { mkdir blodo-bin && git -C blodo-bin init -b master; }
cp packaging/aur/PKGBUILD packaging/aur/.SRCINFO blodo-bin/
git -C blodo-bin add PKGBUILD .SRCINFO
git -C blodo-bin commit -m "blodo-bin 0.3.0"
git -C blodo-bin push origin master
```

The AUR creates the repository with that first push.

## Keeping it updated

- Package changes (dependencies, layout, files): edit the `PKGBUILD` here. The
  workflow reads the template from the default branch, so it picks the change up
  on the next run. Regenerate `.SRCINFO` here too (`makepkg --printsrcinfo >
  .SRCINFO`) so a manual push stays consistent.
- `pkgver`, `pkgrel` and the hashes: leave them alone. The workflow rewrites
  them from each published release; the values here are only for the first push.