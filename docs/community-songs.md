# Community songs

Browsing and downloads are public. Empty strings in `site/config.js` keep uploads closed. See [the song format](song-format.md). Use mono or stereo Vorbis at 8–48 kHz. The longest file must match the chart length within one second. Include a source unless the license is `own`.

## Done when the repository is created

Checklist for the person creating the public repository. Run once after the first push to `main`, replacing OWNER and REPO. These commands assume a new Pages site and no existing protection rules.

```sh
gh repo edit OWNER/REPO --default-branch main --enable-issues --delete-branch-on-merge
gh label create song --repo OWNER/REPO --color FFD354 --description 'Community song for review'
gh api --method POST repos/OWNER/REPO/pages -f build_type=workflow
gh api --method PUT repos/OWNER/REPO/branches/main/protection --input - <<'JSON'
{
  "required_status_checks": {"strict": true, "contexts": ["Song check"]},
  "enforce_admins": false,
  "required_pull_request_reviews": {
    "dismiss_stale_reviews": true,
    "required_approving_review_count": 1
  },
  "restrictions": null,
  "allow_force_pushes": false,
  "allow_deletions": false
}
JSON
owner_id=$(gh api users/OWNER --jq .id)
gh api --method POST repos/OWNER/REPO/rulesets --input - <<JSON
{
  "name": "Only the owner updates main",
  "target": "branch",
  "enforcement": "active",
  "bypass_actors": [{"actor_type":"User","actor_id":$owner_id,"bypass_mode":"always"}],
  "conditions": {"ref_name":{"include":["refs/heads/main"],"exclude":[]}},
  "rules": [{"type":"update"}]
}
JSON
gh workflow run pages.yml --repo OWNER/REPO --ref main
```

Use [Pages from Actions](https://docs.github.com/en/rest/pages/pages) at `https://OWNER.github.io/REPO/`. Only host trusted projects on this origin. For this personal repository, the [update rule](https://docs.github.com/en/rest/repos/rules#create-a-repository-ruleset) reserves pushes and merges to main for the owner. The upload app cannot merge even after approval.

[Branch protection](https://docs.github.com/en/rest/branches/branch-protection) requires an up-to-date branch, a passing **Song check** and one approval. The owner can approve the bot's PRs and push their own work without a second person. Admins can bypass checks, so never use bypass for submissions. Update stale branches and wait for a fresh check. Every PR to main runs the base validator against proposed files as data. It decodes new audio with FFmpeg and checks the combined catalogue for duplicate IDs, duplicate folders and a 900 MB site limit.

## Left for the owner

Use [Vercel Hobby](https://vercel.com/docs/plans/hobby) for personal, noncommercial use. Replace OWNER and REPO with your GitHub login and repository name.

1. In Vercel, import **OWNER/REPO** with **Framework Preset** set to **Other** and **Root Directory** set to `server`.
2. Enable **Include files outside the root directory** for the shared validator.
3. Check **Node.js Version** is **24.x**, **Fluid compute** is on and **Production Branch** is `main`.
4. Copy the production HTTPS address without the final slash. Below, this is `API_ORIGIN`.
5. In GitHub → Settings → Developer settings → OAuth Apps, register a [sign-in app](https://docs.github.com/en/apps/oauth-apps/building-oauth-apps/authorizing-oauth-apps). Use **Homepage URL** `https://OWNER.github.io/REPO/` and **Authorization callback URL** `API_ORIGIN/api/upload`.
6. Click **Generate a new client secret**. Save it privately for step 12.
7. In Developer settings → GitHub Apps, register a separate [upload app](https://docs.github.com/en/apps/creating-github-apps/authenticating-with-a-github-app/generating-an-installation-access-token-for-a-github-app) with **Webhook → Active** off and **Only on this account** selected.
8. Set **Repository permissions → Contents** and **Pull requests** to **Read and write**. Give no other optional permissions or bypass.
9. Click **Generate a private key**. Keep the downloaded file private.
10. Under **Install App**, select **Only select repositories → OWNER/REPO**.
11. In the repository’s **Settings → Secrets and variables → Actions → Variables**, add `SONG_BOT` with the app URL’s last part followed by `[bot]`.
12. In Vercel → Settings → **Environment Variables**, add the five values below to **Production** only.
13. In **Firewall → Configure → New Rule**, set **Request Path** equals `/api/upload`, **Rate Limit**, **Fixed Window**, 30 requests per 60 seconds, **IP**, **Too Many Requests (429)**. [Hobby includes one rule and one million allowed requests](https://vercel.com/docs/vercel-firewall/vercel-waf/rate-limiting).
14. Edit `site/config.js` on main with only public values. Set `repository` to `OWNER/REPO`, `api` to `API_ORIGIN` and `clientId` to the sign-in app’s **Client ID**.
15. Redeploy Vercel from the same revision as Pages after any secret change.

| Name | Value |
| --- | --- |
| `OAUTH_SECRET` | Sign-in app client secret |
| `BOT_CLIENT_ID` | Upload app **Client ID** |
| `BOT_INSTALLATION_ID` | Number at the end of the installed app’s **Configure** URL |
| `BOT_PRIVATE_KEY` | Entire private key file, including its line breaks |
| `SESSION_SECRET` | New 64-character random password from a password manager |

## Uploads and capacity

GitHub must confirm the account is at least seven days old. Sign-in requests no scopes and lasts one hour in the same tab. The checkbox starts a SHA-256 proof of work in a background thread. It slows bots but cannot prove a human is present. Each file requires a ten-minute proof tied to the account and file hashes. Retries reuse stored files. Receipts expire 15 minutes after the challenge starts and can be reused after closure until then. The final request rechecks the blobs and validates the whole song. A new song ID and folder are required. Uploads pause if Pages lacks the index for the current songs tree.

Checked 2026-12-30. [Vercel Functions on Hobby with Fluid compute](https://vercel.com/docs/functions/limitations) allow 4.5 MB per request, 300 seconds per invocation, 2 GB memory and one vCPU. The browser sends one raw file at a time, up to 2 MiB for the chart and 4 MiB for each of five audio files. [Monthly Hobby allowances](https://vercel.com/docs/plans/hobby) include four active CPU hours, 360 GB-hours of provisioned memory and one million invocations.

[GitHub Pages](https://docs.github.com/en/pages/getting-started-with-github-pages/github-pages-limits) allows a 1 GB site and a soft 100 GB/month transfer limit. [Standard public runners](https://docs.github.com/en/billing/concepts/product-billing/github-actions) have no monthly minutes charge. The [app installation](https://docs.github.com/en/rest/using-the-rest-api/rate-limits-for-the-rest-api) starts at 5,000 REST requests/hour.

## Review and removal

Check the bot author, `song` label, green song check, one new folder, unique ID, license, attribution, playability and audio rights. Verify official edits against the original. Leave the submission title and song ID line intact. Approve and merge to publish or close to reject. Closing releases one of three slots automatically. If submission was interrupted, inspect unlabelled PRs and abandoned `song/<id>/<slot>` branches.

Use Issues → Report a song for rights or quality problems. Remove a song by deleting its entire folder in a reviewed PR. Previous commits, uploads and downloaded copies can remain accessible.

## Local checks

Use Node 24, Git and Bash (Git for Windows includes Bash). Put FFmpeg on PATH for the audio decode test. Run `node --test tests/site/` from the repository root. With the Node `yaml` package available, parse the workflows and issue form with

```sh
node -e "for (const path of process.argv.slice(1)) require('yaml').parse(require('fs').readFileSync(path,'utf8'))" .github/workflows/*.yml .github/ISSUE_TEMPLATE/song-report.yml
```

A future leaderboard could reuse GitHub sign-in and the one-hour session. It could bind the proof to a score submission and verify gameplay separately.
